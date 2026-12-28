#include "cpp_arity.hpp"

#include "analysis/parse/children.hpp"
#include "cpp_declarators.hpp"
#include "cpp_spelling.hpp"
#include "cpp_types.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// The identifier a callee or a declarator ends in: `f` of `a::b<int>::f<T>`.
TSNode last_name(TSNode node) {
    for (;;) {
        const auto kind = type_of(node);
        if (kind == "field_expression") {
            node = field_of(node, Field::field);
        } else if (kind == "qualified_identifier" || kind == "template_function" ||
                   kind == "template_method") {
            node = field_of(node, Field::name);
        } else if (kind == "parenthesized_declarator") { // `int (f)(int);`
            node = ts_node_named_child(node, 0);
        } else {
            return node;
        }
    }
}

/// Arity::parameters: never kUnknownParameters.
std::uint32_t types_hash(std::string_view types) {
    return std::max(static_cast<std::uint32_t>(core::hash64(types)), kUnknownParameters + 1);
}

/// Where the name of the function `node` declares starts: the innermost
/// declarator's, for `int (*f(int))(char)` too, and that of a conversion.
std::optional<std::uint32_t> function_name(TSNode node) {
    TSNode function{};
    TSNode name{};
    while (!ts_node_is_null(node)) {
        if (type_of(node) == "function_declarator") {
            function = node;
        } else if (const auto last = last_name(node); type_of(last) == "operator_cast") {
            name = last;
            break;
        }
        node = inner_declarator(node);
    }
    if (!ts_node_is_null(function)) {
        name = last_name(field_of(function, Field::declarator));
    }
    return ts_node_is_null(name) ? std::nullopt : std::optional(ts_node_start_byte(name));
}

bool conditional(TSNode node) {
    return type_of(node).starts_with("preproc_");
}

/// Where a directive's `#` is, from `from` on: the first character of its line.
std::size_t directive(std::string_view text, std::size_t from = 0) {
    for (auto at = text.find('#', from); at != std::string_view::npos;
         at = text.find('#', at + 1)) {
        const auto before = text.substr(0, at).find_last_not_of(" \t");
        if (before == std::string_view::npos || text[before] == '\n') {
            return at;
        }
    }
    return std::string_view::npos;
}

/// How many more `#if`s than `#endif`s `text` holds.
int branches(std::string_view text) {
    int out = 0;
    for (auto at = directive(text); at != std::string_view::npos; at = directive(text, at + 1)) {
        const auto name = text.substr(std::min(text.find_first_not_of("# \t", at), text.size()));
        out += name.starts_with("if") ? 1 : 0;
        out -= name.starts_with("endif") ? 1 : 0;
    }
    return out;
}

/// The text of `node` with its raw strings blanked: a line of one that starts
/// with `#` is text, no directive.
std::string without_raw_strings(TSNode node, std::string_view source) {
    std::string out(parse::node_text(node, source));
    const auto base = ts_node_start_byte(node);
    std::vector<TSNode> open{node};
    while (!open.empty()) {
        const auto at = open.back();
        open.pop_back();
        if (type_of(at) == "raw_string_literal") {
            std::fill(out.begin() + (ts_node_start_byte(at) - base),
                      out.begin() + (ts_node_end_byte(at) - base), ' ');
            continue;
        }
        for (const TSNode child : parse::named_children(at)) {
            open.push_back(child);
        }
    }
    return out;
}

/// The parameters of `list` outside the `#if`s in it, whose directives the
/// grammar reads as errors, some inside a parameter; none when `list` has no
/// `#if`, or another error too.
std::optional<std::uint32_t> certain_parameters(TSNode list, std::string_view source) {
    if (directive(parse::node_text(list, source)) == std::string_view::npos) {
        return std::nullopt; // the common case, before any copy
    }
    const auto blanked = without_raw_strings(list, source);
    const std::string_view whole(blanked);
    if (directive(whole) == std::string_view::npos) {
        return std::nullopt;
    }
    const auto base = ts_node_start_byte(list);
    std::uint32_t out = 0;
    bool any = false;
    int depth = 0;
    for (const TSNode child : parse::children(list)) {
        if (type_of(child) == "comment") {
            continue;
        }
        const auto text = whole.substr(ts_node_start_byte(child) - base,
                                       ts_node_end_byte(child) - ts_node_start_byte(child));
        const bool split = directive(text) != std::string_view::npos;
        if (depth == 0 && !split && ts_node_has_error(child)) {
            return std::nullopt;
        }
        any = any || split;
        out += depth == 0 && type_of(child) == "parameter_declaration" ? 1U : 0U;
        depth += branches(text);
    }
    return any && depth == 0 ? std::optional(out) : std::nullopt;
}

/// A syntax error where the count is read. One in a default value is none: the
/// grammar reads `= {}` as a literal that misses its type.
bool misread(TSNode list) {
    for (const TSNode parameter : parse::children(list)) {
        if (type_of(parameter) != "optional_parameter_declaration") {
            if (ts_node_has_error(parameter)) {
                return true;
            }
            continue;
        }
        const auto value = field_of(parameter, Field::default_value);
        for (const TSNode part : parse::children(parameter)) {
            if (!ts_node_eq(part, value) && ts_node_has_error(part)) {
                return true;
            }
        }
    }
    return false;
}

bool owns_arity(DefKind kind) {
    return callable(kind) || kind == DefKind::variable || kind == DefKind::constant;
}

/// `f(T)`: `T` may be another name of `void`, and then `f` takes nothing.
bool may_be_void(TSNode parameter) {
    const auto type = type_of(field_of(parameter, Field::type));
    return ts_node_is_null(field_of(parameter, Field::declarator)) &&
           (type == "type_identifier" || type == "qualified_identifier");
}

} // namespace

void CppArities::call(TSNode node) {
    const auto name = last_name(field_of(node, Field::function));
    const auto list = field_of(node, Field::arguments);
    if (ts_node_is_null(name) || type_of(list) != "argument_list" || ts_node_has_error(list)) {
        return;
    }
    std::uint32_t passed = 0;
    for (const TSNode argument : parse::named_children(list)) {
        if (type_of(argument) == "parameter_pack_expansion" || conditional(argument)) {
            return;
        }
        passed += type_of(argument) == "comment" ? 0U : 1U;
    }
    if (passed < kAnyArity) {
        calls_.push_back({ts_node_start_byte(name), static_cast<std::uint8_t>(passed)});
    }
}

void CppArities::function(TSNode node, std::string_view source) {
    const bool conversion = type_of(node) == "operator_cast"; // its declarator is in its name
    const auto name = conversion ? node : last_name(field_of(node, Field::declarator));
    node = conversion ? conversion_function(node) : node;
    const auto list = ts_node_is_null(node) ? node : field_of(node, Field::parameters);
    if (ts_node_is_null(name) || ts_node_is_null(list)) {
        return;
    }
    if (const auto certain = certain_parameters(list, source)) {
        if (*certain < kAnyArity) {
            functions_.push_back({ts_node_start_byte(name), static_cast<std::uint8_t>(*certain),
                                  kAnyArity, kUnknownParameters});
        }
        return;
    }
    if (misread(list)) {
        return;
    }
    std::uint32_t least = 0;
    std::uint32_t most = 0;
    bool variadic = false;
    bool maybe_none = false;
    Spelling types(source, aliases_, false);
    Spelling bare(source, aliases_, true);
    const auto spell = [&](TSNode part, std::string_view end) {
        for (auto* const each : {&types, &bare}) {
            each->type(part);
            each->add(end);
        }
    };
    for (const TSNode parameter : parse::children(list)) {
        const auto kind = type_of(parameter);
        if (ts_node_is_extra(parameter)) {
            continue;
        }
        if (parse::node_text(parameter, source) == "void") {
            continue; // `(void)`: no parameter
        }
        if (ts_node_is_named(parameter) || kind == "...") {
            spell(parameter, ",");
        }
        // C's grammar has its own name for `...`, and reads `int f(a, b) int a, b; { }` as names,
        // which no call is checked against.
        if (kind == "..." || kind == "variadic_parameter_declaration" ||
            kind == "variadic_parameter" || kind == "identifier") {
            variadic = true;
        } else if (kind == "optional_parameter_declaration") {
            ++most;
        } else if (kind == "parameter_declaration") {
            ++least;
            ++most;
            maybe_none = may_be_void(parameter);
        }
    }
    for (const TSNode after : parse::children(node)) {
        if (type_of(after) == "type_qualifier" || type_of(after) == "ref_qualifier" ||
            type_of(after) == "requires_clause") {
            spell(after, ";"); // `at() const` overloads `at()`
        }
    }
    const bool may_take_void = most == 1 && maybe_none;
    if (may_take_void) {
        least = 0;
    }
    if (most < kAnyArity) {
        // An uncertain parameter count must not be used to prove an object-only dispatch.
        const auto object =
            variadic || may_take_void ? std::uint8_t{0} : cpp_object_shape(node, source);
        functions_.push_back({ts_node_start_byte(name), static_cast<std::uint8_t>(least),
                              variadic ? kAnyArity : static_cast<std::uint8_t>(most),
                              types_hash(types.text()), types_hash(bare.text()), object});
    }
}

void CppArities::definition(TSNode node) {
    for (const TSNode child : parse::named_children(node)) {
        if (const auto kind = type_of(child);
            kind == "delete_method_clause" || kind == "pure_virtual_clause") {
            return;
        }
    }
    if (const auto name = function_name(node)) {
        defined_.push_back(*name);
    }
}

void CppArities::variable(TSNode name, bool defined) {
    static const auto parameters = types_hash("a variable"); // one name, one variable
    const auto at = ts_node_start_byte(name);
    functions_.push_back({at, 0, kAnyArity, parameters, parameters});
    if (defined) {
        defined_.push_back(at);
    }
}

void CppArities::templated(TSNode node, std::string_view source) {
    const auto signature = [&](TSNode declared, bool bare) {
        Spelling out(source, aliases_, bare);
        out.head(field_of(node, Field::parameters));
        for (const TSNode child : parse::named_children(node)) {
            if (type_of(child) == "requires_clause") {
                out.type(child);
            }
        }
        out.result(declared);
        return out.text();
    };
    for (const TSNode declared : parse::named_children(node)) {
        if (const auto name = function_name(declared)) {
            templated_.push_back({*name, signature(declared, false), signature(declared, true)});
        }
    }
}

void CppArities::c_function(TSNode node, std::string_view source) {
    auto declarator = node;
    while (!ts_node_is_null(declarator) && type_of(declarator) != "function_declarator") {
        declarator = field_of(declarator, Field::declarator);
    }
    if (ts_node_is_null(declarator)) {
        return;
    }
    const auto known = functions_.size();
    function(declarator, source);
    const auto list = field_of(declarator, Field::parameters);
    const bool defined = type_of(node) == "function_definition";
    if (functions_.size() > known && !defined && ts_node_named_child_count(list) == 0) {
        functions_.back().most = kAnyArity; // `f();` takes whatever its definition says
        functions_.back().parameters = kUnknownParameters;
    }
    if (defined) {
        definition(node);
    }
    for (const TSNode child : parse::named_children(node)) {
        if (type_of(child) == "storage_class_specifier" &&
            parse::node_text(child, source) == "static") {
            internal_.push_back(
                ts_node_start_byte(last_name(field_of(declarator, Field::declarator))));
        }
    }
}

void CppArities::finish(FileFacts& facts) {
    std::ranges::sort(internal_);
    std::ranges::sort(defined_);
    std::ranges::stable_sort(templated_, {}, &Template::name);
    auto& out = facts.arity.edit();
    std::ranges::stable_sort(calls_, {}, &Call::name);
    const auto& refs = facts.refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] != RefContext::call) {
            continue;
        }
        const auto at =
            std::ranges::lower_bound(calls_, refs.range[r].bytes.begin, {}, &Call::name);
        if (at != calls_.end() && at->name == refs.range[r].bytes.begin) {
            out.call.push_back(r);
            out.passed.push_back(at->passed);
        }
    }
    std::ranges::stable_sort(functions_, {}, &Function::name);
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (!owns_arity(defs.kind[d])) {
            continue;
        }
        const auto at = std::ranges::lower_bound(functions_, defs.name_range[d].bytes.begin, {},
                                                 &Function::name);
        if (at != functions_.end() && at->name == defs.name_range[d].bytes.begin) {
            out.function.push_back(d);
            out.least.push_back(at->least);
            out.most.push_back(at->most);
            auto parameters = at->parameters;
            auto bare = at->bare;
            std::uint8_t object_shape = 0;
            const auto head = std::ranges::lower_bound(templated_, at->name, {}, &Template::name);
            if (parameters != kUnknownParameters) {
                if (head != templated_.end() && head->name == at->name) {
                    parameters = types_hash(head->head + std::to_string(parameters));
                    bare = types_hash(head->bare + std::to_string(bare));
                } else {
                    object_shape = at->object_shape;
                }
            }
            out.parameters.push_back(parameters);
            out.bare.push_back(parameters == kUnknownParameters || bare == parameters ? 0 : bare);
            out.shape.push_back(static_cast<std::uint8_t>(
                object_shape |
                (std::ranges::binary_search(defined_, at->name) ? cpp_shape::body : 0) |
                (std::ranges::binary_search(internal_, at->name) ? cpp_shape::internal : 0)));
        }
    }
}

} // namespace ulsp::analysis::extract::detail
