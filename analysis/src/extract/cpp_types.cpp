#include "cpp_types.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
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

template <std::size_t N>
bool one_of(Text word, const std::array<Text, N>& words) {
    return std::ranges::find(words, word) != words.end();
}

std::string value_of(const std::string& type) {
    return type.empty() ? type : type + "{}";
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
        if (kind == "compound_literal_expression") {
            return value_of(cpp_type_text(text(field_of(node, Field::type))));
        }
        if (kind == "cast_expression") {
            return value_of(cpp_type_text(text(field_of(node, Field::type))));
        }
        if (kind == "new_expression") {
            const auto type = cpp_type_text(text(field_of(node, Field::type)));
            return type.empty() ? type : type + "*{}";
        }
        return kind == "call_expression" ? call(node, depth) : std::string{};
    }

    std::string object(TSNode field_expression, int depth) const {
        auto out = of(field_of(field_expression, Field::argument), depth + 1);
        return text(field_of(field_expression, Field::operator_)) == "->"
                   ? then(std::move(out), "*")
                   : out;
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
        if (type_of(function) == "field_expression") {
            auto out = of(function, depth + 1);
            return out.empty() ? out : out + "()";
        }
        const auto [name, arguments] = callee_of(text(function));
        if (name.empty() || name.find_first_of("(*") != std::string::npos) {
            return {};
        }
        constexpr std::array<Text, 4> casts{"static_cast", "dynamic_cast", "const_cast",
                                            "reinterpret_cast"};
        if (one_of(name, casts)) {
            return value_of(arguments);
        }
        // `::std::move` is `std::move`: the library's names are asked by one spelling.
        const auto library = Text(name).substr(Text(name).starts_with("::std::") ? 2 : 0);
        constexpr std::array<Text, 3> same{"std::move", "std::forward", "std::as_const"};
        const auto list = field_of(node, Field::arguments);
        if (one_of(library, same)) {
            // `std::forward<S>(v)` is an `S`, whatever `v` is.
            if (ts_node_named_child_count(list) != 1 ||
                arguments.find_first_of(",.") != std::string::npos) {
                return {};
            }
            return then(arguments.empty() ? of(ts_node_named_child(list, 0), depth + 1)
                                          : value_of(arguments),
                        "std");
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
        } else if (kind != "reference_declarator" && kind != "attributed_declarator") {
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
    if (const auto written = parse::node_text(type, source);
        type_of(type) == "placeholder_type_specifier" || written == "auto") {
        if (written == "auto" && !ts_node_is_null(trailing) && !outside) {
            // Outside its class a result in front is looked up there, and one
            // behind in the class: only the first is told here.
            out.type = value_of(cpp_type_text(parse::node_text(trailing, source)));
        } else if (written == "auto" && !out.function && !ts_node_is_null(value)) {
            out.type = cpp_expression(value, source);
            out.at = ts_node_start_byte(value);
        }
        return out;
    } else {
        // `struct S s`, `struct S { int n; } s`, and nothing of `struct { } s` or `int`.
        const auto kind = type_of(type);
        const bool tagged =
            kind == "struct_specifier" || kind == "class_specifier" || kind == "union_specifier";
        const bool here = tagged && !ts_node_is_null(field_of(type, Field::body));
        const auto tag = here ? field_of(type, Field::name) : TSNode{};
        std::string spelled;
        if (!ts_node_is_null(tag)) {
            spelled = cpp_type_text("struct " + std::string(parse::node_text(tag, source)), tags);
            out.at = ts_node_end_byte(type); // where the name is declared
        } else if (!here && (tagged || kind == "type_identifier" ||
                             kind == "qualified_identifier" || kind == "template_type")) {
            spelled = cpp_type_text(written, tags);
        }
        out.type = spelled.empty() ? spelled : value_of(spelled + stars);
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
