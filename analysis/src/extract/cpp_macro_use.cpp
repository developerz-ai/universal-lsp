#include "cpp_macro_use.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <cstdint>

namespace ulsp::analysis::extract::detail {

bool cpp_macro_use(TSNode name, std::string_view source) {
    const auto type = [](TSNode n) { return std::string_view(ts_node_type(n)); };
    const auto field = [](TSNode n, std::string_view of) {
        return ts_node_child_by_field_name(n, of.data(), static_cast<std::uint32_t>(of.size()));
    };
    const auto declarator = type(name) == "identifier" ? parse::parent_of(name) : TSNode{};
    if (ts_node_is_null(declarator) || type(declarator) != "function_declarator" ||
        type(parse::last_named_child(declarator)) == "trailing_return_type") {
        return false;
    }
    const auto declaration = parse::parent_of(declarator);
    if (type(declaration) != "declaration" || !ts_node_is_null(field(declaration, "type"))) {
        return false;
    }
    auto up = parse::parent_of(declaration);
    while (!ts_node_is_null(up) && type(up) != "field_declaration_list" &&
           type(up) != "declaration_list") {
        up = parse::parent_of(up); // `template <...>`, an `#if`
    }
    if (ts_node_is_null(up) || type(up) == "declaration_list") {
        return true;
    }
    auto cls = field(parse::parent_of(up), "name");
    while (!ts_node_is_null(cls) && type(cls) != "type_identifier") { // `X<T>`, `a::X`
        cls = field(cls, "name");
    }
    return ts_node_is_null(cls) || parse::node_text(cls, source) != parse::node_text(name, source);
}

bool cpp_befriended(TSNode name) {
    const auto type = [](TSNode n) { return std::string_view(ts_node_type(n)); };
    auto up = parse::parent_of(name);
    while (!ts_node_is_null(up) && type(up) != "declaration") {
        if (!type(up).ends_with("_declarator") && type(up) != "qualified_identifier") {
            return false; // a body, a parameter
        }
        up = parse::parent_of(up);
    }
    return !ts_node_is_null(up) && type(parse::parent_of(up)) == "friend_declaration";
}

namespace {

/// Whether a value can read so as a parameter: `mutex`, `ns::kOne`, `make(id)`, `rows[0]`,
/// `row.id`. Not so `int`, `const Row&`, `Row*`, `Row row` and `Box<int>`.
bool may_be_a_value(TSNode parameter) {
    if (type_of(parameter) != "parameter_declaration") {
        return false;
    }
    for (const TSNode child : parse::named_children(parameter)) {
        if (type_of(child) == "ERROR") {
            return true; // the `.` of `row.id`
        }
        if (type_of(child) == "type_qualifier") {
            return false;
        }
    }
    auto type = field_of(parameter, Field::type);
    while (type_of(type) == "qualified_identifier") {
        type = field_of(type, Field::name);
    }
    const auto declarator = type_of(field_of(parameter, Field::declarator));
    return declarator.empty()
               ? type_of(type) == "type_identifier"
               : (type_of(type) == "type_identifier" || type_of(type) == "template_type") &&
                     (declarator == "abstract_function_declarator" ||
                      declarator == "abstract_array_declarator");
}

} // namespace

bool cpp_object(TSNode name) {
    const auto function = parse::parent_of(name);
    if (type_of(name) != "identifier" || type_of(function) != "function_declarator") {
        return false;
    }
    const auto parameters = field_of(function, Field::parameters);
    if (ts_node_named_child_count(parameters) == 0 ||
        !ts_node_eq(parse::last_named_child(function), parameters)) {
        return false; // `Row row();`, `auto row(id) -> Row;`
    }
    for (const TSNode parameter : parse::named_children(parameters)) {
        if (!ts_node_is_extra(parameter) && !may_be_a_value(parameter)) {
            return false;
        }
    }
    auto declaration = parse::parent_of(function);
    while (type_of(declaration) == "pointer_declarator" ||
           type_of(declaration) == "reference_declarator") {
        declaration = parse::parent_of(declaration);
    }
    if (type_of(declaration) != "declaration" ||
        ts_node_is_null(field_of(declaration, Field::type))) {
        return false;
    }
    for (const TSNode child : parse::named_children(declaration)) {
        if (type_of(child) == "storage_class_specifier" &&
            ts_node_type(ts_node_child(child, 0)) == std::string_view("extern")) {
            return false;
        }
    }
    auto up = parse::parent_of(declaration);
    while (!ts_node_is_null(up) && type_of(up) != "compound_statement" &&
           type_of(up) != "declaration_list" && type_of(up) != "field_declaration_list") {
        up = parse::parent_of(up); // an `#if`, a `case`
    }
    return !ts_node_is_null(up) && type_of(up) == "compound_statement";
}

std::vector<MacroUse> cpp_called(std::string_view source, parse::MacroSpan macro) {
    const auto word_at = [&](std::uint32_t at) {
        for (; at < macro.end && !ident(source[at]); ++at) {
            if (source[at] == '"' || source[at] == '\'') { // a text: to its end
                const auto close = source.find(source[at], at + 1);
                at = close < macro.end ? static_cast<std::uint32_t>(close) : macro.end - 1;
            }
        }
        return Span{at, skip_fwd(source, at, ident)};
    };
    const auto capitals = [](std::string_view word) {
        return std::ranges::none_of(word, [](char c) { return c >= 'a' && c <= 'z'; });
    };
    auto word = word_at(macro.begin);
    std::vector<MacroUse> uses{{.at = word, .context = RefContext::call}};
    std::string_view before;
    for (word = word_at(word.end); word.begin < macro.end; word = word_at(word.end)) {
        const auto name = source.substr(word.begin, word.end - word.begin);
        if (macro.kind == parse::MacroSpan::Kind::given) {
            const bool number = name.front() >= '0' && name.front() <= '9';
            const auto in_front = source.substr(0, word.begin);
            if (!number && !in_front.ends_with('.') && !in_front.ends_with("->") &&
                !in_front.ends_with("::")) { // a member's, said of what is in front
                uses.push_back({.at = word, .context = RefContext::read});
            }
        } else if (before.empty() && !capitals(name)) {
            uses.push_back({.at = word, .context = RefContext::type});
        } else if (!before.empty() && capitals(before) && !capitals(name)) {
            uses.push_back({.at = word, .context = RefContext::read});
        }
        before = name;
    }
    return uses;
}

} // namespace ulsp::analysis::extract::detail
