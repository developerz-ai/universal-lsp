#include "cpp_arity.hpp"

#include "cpp_declarators.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <string>
#include <utility>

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

bool conditional(TSNode node) {
    return type_of(node).starts_with("preproc_");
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
    if (ts_node_is_null(name) || ts_node_is_null(list) || misread(list)) {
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
        if (conditional(parameter)) {
            return;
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
    if (most == 1 && maybe_none) {
        least = 0;
    }
    if (most < kAnyArity) {
        functions_.push_back({ts_node_start_byte(name), static_cast<std::uint8_t>(least),
                              variadic ? kAnyArity : static_cast<std::uint8_t>(most),
                              static_cast<std::uint32_t>(core::hash64(types))});
    }
}

void CppArities::finish(FileFacts& facts) {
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
            out.parameters.push_back(at->parameters);
        }
    }
}

} // namespace ulsp::analysis::extract::detail
