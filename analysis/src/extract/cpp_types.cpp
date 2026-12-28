#include "cpp_types.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/grammars.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr int kMaxNesting = 12;
constexpr std::size_t kMaxText = 400;

using Text = std::string_view;

bool is_cpp(TSNode node) {
    static const auto* const cpp = find_grammar("cpp");
    return cpp != nullptr && ts_node_language(node) == cpp->language;
}

template <std::size_t N>
bool one_of(Text word, const std::array<Text, N>& words) {
    return std::ranges::find(words, word) != words.end();
}

std::string value_of(const std::string& type) {
    return type.empty() ? type : type + "{}";
}

char qualifier_of(TSNode node, Text source) {
    char result = '!';
    auto children = parse::children(node);
    for (auto part = children.begin(); part != children.end(); ++part) {
        if (ts_node_has_error(*part)) {
            return '\0';
        }
        const auto* field = part.field();
        if (field != nullptr && Text(field) == "declarator") {
            break;
        }
        const TSNode child = *part;
        if (type_of(child) != "type_qualifier") {
            continue;
        }
        const auto qual = parse::node_text(child, source);
        if (qual != "const") {
            return '\0'; // volatile or a qualifier we do not model
        }
        result = '~';
    }
    return result;
}

// A type descriptor owns its abstract declarator, unlike a declaration's type field.
std::string descriptor(TSNode node, Text source) {
    const auto type = field_of(node, Field::type);
    if (ts_node_is_null(type) || ts_node_has_error(node)) {
        return {};
    }
    auto out = cpp_type_text(parse::node_text(type, source));
    if (out.empty()) {
        return {};
    }
    if (const auto cv = qualifier_of(node, source); cv != '\0') {
        out += cv;
    }
    auto part = field_of(node, Field::declarator);
    for (int depth = 0; !ts_node_is_null(part) && depth < kMaxNesting; ++depth) {
        const auto kind = type_of(part);
        if (kind == "abstract_pointer_declarator") {
            out += '*';
        } else if (kind != "abstract_reference_declarator") {
            return {};
        }
        const auto inner = field_of(part, Field::declarator);
        part = kind == "abstract_reference_declarator" && ts_node_is_null(inner)
                   ? parse::last_named_child(part)
                   : inner;
    }
    return ts_node_is_null(part) ? out : std::string{};
}

std::string cast_type(TSNode function, Text source) {
    while (type_of(function) == "qualified_identifier") {
        function = field_of(function, Field::name);
    }
    if (type_of(function) != "template_function" || ts_node_has_error(function)) {
        return {};
    }
    const auto arguments = field_of(function, Field::arguments);
    TSNode type{};
    for (const TSNode child : parse::named_children(arguments)) {
        if (!ts_node_is_extra(child)) {
            if (!ts_node_is_null(type) || type_of(child) != "type_descriptor") {
                return {};
            }
            type = child;
        }
    }
    return ts_node_is_null(type) ? std::string{} : descriptor(type, source);
}

/// `f` and `<S>` of `f<S>`, `ns::f<S>`.
struct Callee {
    std::string name;
    std::string arguments;
};

Callee callee_of(Text written) {
    const auto text = cpp_type_text(written);
    const auto open = text.ends_with('>') ? text.find('<') : std::string::npos;
    // The first `<` of `A<int>::f<S>` opens the arguments of another name.
    if (open == std::string::npos || text.find(">::", open) != std::string::npos) {
        return {text, {}};
    }
    return {text.substr(0, open), text.substr(open + 1, text.size() - open - 2)};
}

class Expression {
public:
    explicit Expression(Text source) : source_(source) {}

    std::string of(TSNode node, int depth) const {
        const auto kind = type_of(node);
        if (depth > kMaxNesting) {
            return {};
        }
        if (kind == "identifier" || kind == "qualified_identifier") {
            return cpp_type_text(text(node));
        }
        if (kind == "this") {
            return "this";
        }
        if (kind == "parenthesized_expression") {
            return ts_node_named_child_count(node) == 1
                       ? of(ts_node_named_child(node, 0), depth + 1)
                       : std::string{};
        }
        if (kind == "field_expression") {
            const auto field = field_of(node, Field::field);
            return type_of(field) == "field_identifier"
                       ? then(object(node, depth), "." + std::string(text(field)))
                       : std::string{};
        }
        if (kind == "pointer_expression") {
            return then(of(field_of(node, Field::argument), depth + 1),
                        text(field_of(node, Field::operator_)));
        }
        if (kind == "subscript_expression") {
            return then(of(field_of(node, Field::argument), depth + 1), "[]");
        }
        if (kind == "compound_literal_expression" || kind == "cast_expression") {
            const auto type = field_of(node, Field::type);
            return value_of(type_of(type) == "type_descriptor" && is_cpp(node)
                                ? descriptor(type, source_)
                                : cpp_type_text(text(type)));
        }
        if (kind == "new_expression") {
            const auto type = cpp_type_text(text(field_of(node, Field::type)));
            return type.empty() ? type : type + "*{}";
        }
        return kind == "call_expression" ? call(node, depth) : std::string{};
    }

    std::string object(TSNode field_expression, int depth) const {
        auto out = of(field_of(field_expression, Field::argument), depth + 1);
        const auto op = text(field_of(field_expression, Field::operator_));
        if (op == "->") {
            return then(std::move(out), "*");
        }
        return op == "." ? out : std::string{};
    }

private:
    Text text(TSNode node) const {
        return ts_node_is_null(node) ? Text{} : parse::node_text(node, source_);
    }

    static std::string then(std::string base, Text step) {
        if (base.empty() || step.empty() || base.size() > kMaxText) {
            return {};
        }
        base += ' ';
        base += step;
        return base;
    }

    std::string call(TSNode node, int depth) const {
        const auto function = field_of(node, Field::function);
        const auto list = field_of(node, Field::arguments);
        if (type_of(function) == "field_expression") {
            auto out = of(function, depth + 1);
            const bool zero = type_of(list) == "argument_list" && !ts_node_has_error(list) &&
                              std::ranges::all_of(parse::named_children(list), ts_node_is_extra);
            return out.empty() ? out : out + (zero ? ":0()" : "()");
        }
        const auto [name, arguments] = callee_of(text(function));
        constexpr std::array<Text, 4> casts{"static_cast", "dynamic_cast", "const_cast",
                                            "reinterpret_cast"};
        if (one_of(name, casts)) {
            return ts_node_has_error(node) ? std::string{} : value_of(cast_type(function, source_));
        }
        if (name.empty() || name.find_first_of("(*") != std::string::npos) {
            return {};
        }
        // `::std::move` is `std::move`: the library's names are asked by one spelling.
        const auto library = Text(name).substr(Text(name).starts_with("::std::") ? 2 : 0);
        constexpr std::array<Text, 3> same{"std::move", "std::forward", "std::as_const"};
        if (one_of(library, same)) {
            // `std::forward<S>(v)` is an `S`, whatever `v` is.
            if (ts_node_named_child_count(list) != 1 ||
                arguments.find_first_of(",.") != std::string::npos) {
                return {};
            }
            return then(arguments.empty() ? of(ts_node_named_child(list, 0), depth + 1)
                                          : value_of(cast_type(function, source_)),
                        library == "std::as_const" ? "std:const" : "std");
        }
        constexpr std::array<Text, 3> makers{"std::make_unique", "std::make_shared",
                                             "std::make_optional"};
        if (one_of(library, makers)) {
            return arguments.empty() ? std::string{}
                                     : value_of(std::string(library) + "<" + arguments + ">");
        }
        auto whole = arguments.empty() ? name : name + "<" + arguments + ">";
        return whole + "()"; // `Kept<int>()` may be a class's, and that one written out
    }

    Text source_;
};

} // namespace

std::uint8_t cpp_object_shape(TSNode declarator, Text source) {
    if (ts_node_is_null(declarator) || !is_cpp(declarator) || ts_node_has_error(declarator)) {
        return 0;
    }
    std::uint8_t result = kCppMutableObject;
    for (const TSNode child : parse::children(declarator)) {
        const auto kind = type_of(child);
        if (kind == "ref_qualifier" || kind == "&" || kind == "&&" || kind == "requires_clause") {
            return 0;
        }
        if (kind == "type_qualifier") {
            if (parse::node_text(child, source) != "const") {
                return 0;
            }
            result = kCppConstObject;
        }
    }
    const auto parameters = field_of(declarator, Field::parameters);
    for (const TSNode parameter : parse::named_children(parameters)) {
        const auto kind = type_of(parameter);
        if (!ts_node_is_extra(parameter) &&
            ((kind != "parameter_declaration" && kind != "optional_parameter_declaration") ||
             type_of(field_of(parameter, Field::type)) == "placeholder_type_specifier")) {
            return 0;
        }
    }
    return result;
}

std::string cpp_type_text(Text written, Tags tags) {
    if (written.size() > kMaxText || written.find_first_of("(/#\"'\\{") != Text::npos) {
        return {}; // a function type, a comment, an expression
    }
    constexpr std::array<Text, 9> dropped{"const", "volatile", "typename", "struct",  "class",
                                          "union", "enum",     "mutable",  "template"};
    std::string out;
    for (std::size_t i = 0; i < written.size();) {
        if (ident(written[i])) {
            const auto word =
                written.substr(i, skip_fwd(written, static_cast<std::uint32_t>(i), ident) - i);
            if (tags == Tags::apart && (word == "struct" || word == "union" || word == "enum")) {
                out += kTag;
            } else if (!one_of(word, dropped)) {
                out += word;
            }
            i += word.size();
            continue;
        }
        if (!space(written[i]) && written[i] != '&') {
            out += written[i];
        }
        ++i;
    }
    return out;
}

std::string cpp_expression(TSNode node, Text source) {
    return Expression(source).of(node, 0);
}

std::string cpp_receiver(TSNode field_expression, Text source) {
    return Expression(source).object(field_expression, 0);
}

CppDeclared cpp_declared(TSNode type, TSNode declarator, Text source, Tags tags) {
    CppDeclared out;
    std::string stars;
    TSNode value{};
    TSNode trailing{};
    bool known = true;
    bool outside = false; // `S W::f()`
    bool reference = false;
    auto node = declarator;
    for (int depth = 0; depth < kMaxNesting && !ts_node_is_null(node); ++depth) {
        const auto kind = type_of(node);
        if (kind == "identifier" || kind == "field_identifier") {
            break;
        }
        if (kind == "qualified_identifier" || kind == "template_function") {
            outside = outside || kind == "qualified_identifier";
            node = field_of(node, Field::name);
            continue;
        }
        if (kind == "pointer_declarator" || kind == "array_declarator") {
            // `S (*f)()`, `S* (*p)`: what stands inside the parentheses.
            known = known && !out.function;
            stars += '*';
        } else if (kind == "function_declarator") {
            known = known && !out.function;
            out.function = true;
            for (const TSNode child : parse::named_children(node)) {
                if (type_of(child) == "trailing_return_type") {
                    trailing = ts_node_named_child(child, 0);
                }
            }
        } else if (kind == "init_declarator") {
            value = field_of(node, Field::value);
        } else if (kind == "reference_declarator") {
            reference = true;
        } else if (kind != "attributed_declarator") {
            return {}; // a structured binding, an operator, a pack
        }
        const auto inner = field_of(node, Field::declarator);
        node = !ts_node_is_null(inner)           ? inner
               : kind == "attributed_declarator" ? ts_node_named_child(node, 0)
                                                 : parse::last_named_child(node);
    }
    const auto name = type_of(node);
    if (name != "identifier" && name != "field_identifier") {
        return {};
    }
    out.name = node;
    if (!known || ts_node_is_null(type)) {
        return out;
    }
    out.at = ts_node_start_byte(type);
    const bool qualified = tags == Tags::dropped && is_cpp(type);
    const char qualifier = qualified ? qualifier_of(parse::parent_of(type), source) : '\0';
    if (const auto written = parse::node_text(type, source);
        type_of(type) == "placeholder_type_specifier" || written == "auto") {
        if (written == "auto" && !ts_node_is_null(trailing) && !outside) {
            // Outside its class a result in front is looked up there, and one
            // behind in the class: only the first is told here.
            out.type = value_of(qualified && type_of(trailing) == "type_descriptor"
                                    ? descriptor(trailing, source)
                                    : cpp_type_text(parse::node_text(trailing, source)));
        } else if (written == "auto" && !out.function && !ts_node_is_null(value)) {
            out.type = cpp_expression(value, source);
            if (qualified && !out.type.empty()) {
                if (qualifier == '\0' || stars.size() > 1 || (reference && !stars.empty())) {
                    out.type += " cv?";
                } else if (qualifier == '~' && !stars.empty()) {
                    out.type += " pointee-const";
                } else if (qualifier == '~') {
                    out.type += " const";
                } else if (!reference && stars.empty()) {
                    out.type += " copy";
                }
            }
            out.at = ts_node_start_byte(value);
        }
        return out;
    } else {
        // `struct S s`, and nothing of `struct { } s` or `int`.
        const auto kind = type_of(type);
        const bool tagged =
            kind == "struct_specifier" || kind == "class_specifier" || kind == "union_specifier";
        if (kind == "type_identifier" || kind == "qualified_identifier" ||
            kind == "template_type" || (tagged && ts_node_is_null(field_of(type, Field::body)))) {
            auto spelled = cpp_type_text(written, tags);
            if (!spelled.empty() && qualifier != '\0') {
                spelled += qualifier;
            }
            out.type = spelled.empty() ? spelled : value_of(spelled + stars);
        }
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
