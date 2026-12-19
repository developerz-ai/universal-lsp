#include "cpp_arity.hpp"

#include "cpp_declarators.hpp"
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
            node = field_of(node, "field");
        } else if (kind == "qualified_identifier" || kind == "template_function" ||
                   kind == "template_method") {
            node = field_of(node, "name");
        } else {
            return node;
        }
    }
}

/// Never kUnknownParameters.
std::uint32_t types_hash(std::string_view types) {
    return std::max(static_cast<std::uint32_t>(core::hash64(types)), kUnknownParameters + 1);
}

/// What a declarator declares: the next one in, or null at the name.
TSNode inner_declarator(TSNode node) {
    const auto inner = field_of(node, "declarator");
    const bool unnamed = ts_node_is_null(inner) && (type_of(node) == "reference_declarator" ||
                                                    type_of(node) == "parenthesized_declarator");
    return unnamed ? ts_node_named_child(node, 0) : inner;
}

/// Where the name of the function `node` declares starts: the innermost
/// declarator's, for `int (*f(int))(char)` too.
std::optional<std::uint32_t> function_name(TSNode node) {
    TSNode function{};
    while (!ts_node_is_null(node)) {
        if (type_of(node) == "function_declarator") {
            function = node;
        }
        node = inner_declarator(node);
    }
    const auto name =
        ts_node_is_null(function) ? function : last_name(field_of(function, "declarator"));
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
        for (std::uint32_t i = 0; i < ts_node_named_child_count(at); ++i) {
            open.push_back(ts_node_named_child(at, i));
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
    for (std::uint32_t i = 0; i < ts_node_child_count(list); ++i) {
        const auto child = ts_node_child(list, i);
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
    for (std::uint32_t i = 0; i < ts_node_child_count(list); ++i) {
        const auto parameter = ts_node_child(list, i);
        if (type_of(parameter) != "optional_parameter_declaration") {
            if (ts_node_has_error(parameter)) {
                return true;
            }
            continue;
        }
        const auto value = field_of(parameter, "default_value");
        for (std::uint32_t c = 0; c < ts_node_child_count(parameter); ++c) {
            const auto part = ts_node_child(parameter, c);
            if (!ts_node_eq(part, value) && ts_node_has_error(part)) {
                return true;
            }
        }
    }
    return false;
}

/// The tokens of a parameter that make its type: no name, no default value, no
/// comment, and no `const` of the value itself, which changes no function.
void spell_type(TSNode node, bool declarator, std::string_view source, std::string& out) {
    const auto count = ts_node_child_count(node);
    if (count == 0) {
        if (!declarator || type_of(node) != "identifier") {
            out += parse::node_text(node, source);
            out += ' ';
        }
        return;
    }
    const bool parameter = type_of(node).ends_with("parameter_declaration");
    const auto inner = parameter ? type_of(field_of(node, "declarator")) : std::string_view{};
    const bool by_value = parameter && (inner.empty() || inner == "identifier");
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto child = ts_node_child(node, i);
        const char* const name = ts_node_field_name_for_child(node, i);
        const std::string_view field = name == nullptr ? std::string_view{} : name;
        if (ts_node_is_extra(child) || field == "default_value" ||
            (parameter && type_of(child) == "=") ||
            (by_value && type_of(child) == "type_qualifier")) {
            continue;
        }
        spell_type(child, field == "declarator" || (declarator && field.empty()), source, out);
    }
}

/// What tells one template head from another: kinds and types of the parameters
/// and the constraints; no names, no defaults, `class` for `typename`.
void spell_head(TSNode list, std::string_view source, std::string& out) {
    out += '<';
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto parameter = ts_node_named_child(list, i);
        const auto kind = type_of(parameter);
        if (ts_node_is_extra(parameter)) {
            continue;
        }
        if (kind == "template_template_parameter_declaration") {
            spell_head(field_of(parameter, "parameters"), source, out);
            out += "class";
        } else if (kind.ends_with("type_parameter_declaration")) {
            out += kind.starts_with("variadic") ? "class..." : "class";
        } else {
            spell_type(parameter, false, source, out);
        }
        out += ',';
    }
    out += '>';
}

/// What the function declared by `node` returns: the type and its qualifiers,
/// and every declarator around the function's own. Templates overload on it.
void spell_result(TSNode node, std::string_view source, std::string& out) {
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const char* const field = ts_node_field_name_for_child(node, i);
        const auto child = ts_node_child(node, i);
        if (type_of(child) == "type_qualifier" ||
            (field != nullptr && std::string_view(field) == "type")) {
            spell_type(child, false, source, out);
        }
    }
    TSNode function{};
    for (auto at = field_of(node, "declarator"); !ts_node_is_null(at); at = inner_declarator(at)) {
        function = type_of(at) == "function_declarator" ? at : function;
    }
    for (auto at = field_of(node, "declarator"); !ts_node_is_null(at); at = inner_declarator(at)) {
        const bool own = ts_node_eq(at, function);
        const auto inner = inner_declarator(at);
        for (std::uint32_t i = 0; i < ts_node_child_count(at); ++i) {
            const auto child = ts_node_child(at, i);
            if (own ? type_of(child) == "trailing_return_type" : !ts_node_eq(child, inner)) {
                spell_type(child, false, source, out);
            }
        }
        if (own) {
            return;
        }
    }
}

/// `f(T)`: `T` may be another name of `void`, and then `f` takes nothing.
bool may_be_void(TSNode parameter) {
    const auto type = type_of(field_of(parameter, "type"));
    return ts_node_is_null(field_of(parameter, "declarator")) &&
           (type == "type_identifier" || type == "qualified_identifier");
}

} // namespace

void CppArities::call(TSNode node) {
    const auto name = last_name(field_of(node, "function"));
    const auto list = field_of(node, "arguments");
    if (ts_node_is_null(name) || type_of(list) != "argument_list" || ts_node_has_error(list)) {
        return;
    }
    std::uint32_t passed = 0;
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto argument = ts_node_named_child(list, i);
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
    const auto name = last_name(field_of(node, "declarator"));
    const auto list = field_of(node, "parameters");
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
    std::string types;
    for (std::uint32_t i = 0; i < ts_node_child_count(list); ++i) {
        const auto parameter = ts_node_child(list, i);
        const auto kind = type_of(parameter);
        if (ts_node_is_extra(parameter)) {
            continue;
        }
        if (parse::node_text(parameter, source) == "void") {
            continue; // `(void)`: no parameter
        }
        if (ts_node_is_named(parameter) || kind == "...") {
            spell_type(parameter, false, source, types);
            types += ',';
        }
        if (kind == "..." || kind == "variadic_parameter_declaration") {
            variadic = true;
        } else if (kind == "optional_parameter_declaration") {
            ++most;
        } else if (kind == "parameter_declaration") {
            ++least;
            ++most;
            maybe_none = may_be_void(parameter);
        }
    }
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const auto after = ts_node_child(node, i);
        if (type_of(after) == "type_qualifier" || type_of(after) == "ref_qualifier" ||
            type_of(after) == "requires_clause") {
            spell_type(after, false, source, types); // `at() const` overloads `at()`
            types += ';';
        }
    }
    if (most == 1 && maybe_none) {
        least = 0;
    }
    if (most < kAnyArity) {
        functions_.push_back({ts_node_start_byte(name), static_cast<std::uint8_t>(least),
                              variadic ? kAnyArity : static_cast<std::uint8_t>(most),
                              types_hash(types)});
    }
}

void CppArities::definition(TSNode node) {
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto kind = type_of(ts_node_named_child(node, i));
        if (kind == "delete_method_clause" || kind == "pure_virtual_clause") {
            return;
        }
    }
    if (const auto name = function_name(node)) {
        defined_.push_back(*name);
    }
}

void CppArities::templated(TSNode node, std::string_view source) {
    std::string head;
    spell_head(field_of(node, "parameters"), source, head);
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        if (const auto child = ts_node_named_child(node, i); type_of(child) == "requires_clause") {
            spell_type(child, false, source, head);
        }
    }
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto declared = ts_node_named_child(node, i);
        if (const auto name = function_name(declared)) {
            auto signature = head;
            spell_result(declared, source, signature);
            templated_.push_back({*name, std::move(signature)});
        }
    }
}

void CppArities::c_function(TSNode node, std::string_view source) {
    auto declarator = node;
    while (!ts_node_is_null(declarator) && type_of(declarator) != "function_declarator") {
        declarator = field_of(declarator, "declarator");
    }
    if (ts_node_is_null(declarator)) {
        return;
    }
    const auto known = functions_.size();
    function(declarator, source);
    const auto list = field_of(declarator, "parameters");
    const bool defined = type_of(node) == "function_definition";
    if (functions_.size() > known && !defined && ts_node_named_child_count(list) == 0) {
        functions_.back().most = kAnyArity; // `f();` takes whatever its definition says
        functions_.back().parameters = kUnknownParameters;
    }
    if (defined) {
        definition(node);
    }
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto child = ts_node_named_child(node, i);
        if (type_of(child) == "storage_class_specifier" &&
            parse::node_text(child, source) == "static") {
            internal_.push_back(ts_node_start_byte(last_name(field_of(declarator, "declarator"))));
        }
    }
}

void CppArities::finish(FileFacts& facts) {
    std::ranges::sort(internal_);
    std::ranges::sort(defined_);
    std::ranges::stable_sort(templated_, {}, &Template::name);
    auto& out = facts.cpp.edit().arity;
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
        if (defs.kind[d] != DefKind::function && defs.kind[d] != DefKind::method) {
            continue;
        }
        const auto at = std::ranges::lower_bound(functions_, defs.name_range[d].bytes.begin, {},
                                                 &Function::name);
        if (at != functions_.end() && at->name == defs.name_range[d].bytes.begin) {
            out.function.push_back(d);
            out.least.push_back(at->least);
            out.most.push_back(at->most);
            auto parameters = at->parameters;
            const auto head = std::ranges::lower_bound(templated_, at->name, {}, &Template::name);
            if (parameters != kUnknownParameters && head != templated_.end() &&
                head->name == at->name) {
                parameters = types_hash(head->head + std::to_string(parameters));
            }
            out.parameters.push_back(parameters);
            out.shape.push_back(static_cast<std::uint8_t>(
                (std::ranges::binary_search(defined_, at->name) ? cpp_shape::body : 0) |
                (std::ranges::binary_search(internal_, at->name) ? cpp_shape::internal : 0)));
        }
    }
}

void c_functions_into(FileFacts& facts, TSNode root, std::string_view source) {
    CppArities arities;
    std::vector<TSNode> open{root};
    while (!open.empty()) {
        const auto around = open.back();
        open.pop_back();
        for (std::uint32_t i = 0; i < ts_node_named_child_count(around); ++i) {
            const auto node = ts_node_named_child(around, i);
            const auto kind = type_of(node);
            if (kind == "function_definition" || kind == "declaration") {
                arities.c_function(node, source);
            } else if (conditional(node) || kind == "linkage_specification" ||
                       kind == "declaration_list") {
                open.push_back(node);
            }
        }
    }
    arities.finish(facts);
}

} // namespace ulsp::analysis::extract::detail
