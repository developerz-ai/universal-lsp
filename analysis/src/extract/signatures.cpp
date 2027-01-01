#include "signatures.hpp"

#include "analysis/extract/rules.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "import_scopes.hpp"
#include "java_parameters.hpp"
#include "rust_attributes.hpp"
#include "script_blocks.hpp"
#include "typescript_accepts.hpp"
#include "typescript_signatures.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// A list longer than this is not kept: nobody tells two methods apart by it.
constexpr std::size_t kLongestList = 512;

using parse::field;

std::string_view text_of(TSNode node, std::string_view source) {
    return parse::node_text(node, source);
}

bool word(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return c == '_' || byte >= 0x80 || std::isalnum(byte) != 0;
}

/// Adds `text` without its white space, but for one blank where two words meet (`chan int`).
void add(std::string& out, std::string_view text) {
    bool gap = false;
    for (const char c : text) {
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            gap = true;
            continue;
        }
        if (gap && !out.empty() && word(out.back()) && word(c)) {
            out += ' ';
        }
        gap = false;
        out += c;
    }
}

/// Starts another parameter of `out`, which begins with `(`.
void next(std::string& out) {
    out += out.back() == '(' ? "" : ",";
}

/// `(K,V)` of `partial class Till<K, V>`, whose other parts name them so too: a `partial class
/// Till` is another class. Empty where the head has a constructor, which arguments_told() counts.
std::string csharp_types(TSNode type, std::string_view source) {
    bool partial = false;
    TSNode types{};
    for (const TSNode part : parse::named_children(type)) {
        if (type_of(part) == "parameter_list") {
            return {};
        }
        partial = partial || parse::node_text(part, source) == "partial";
        types = type_of(part) == "type_parameter_list" ? part : types;
    }
    if (!partial || ts_node_is_null(types)) {
        return {};
    }
    std::string out = "(";
    for (const TSNode each : parse::named_children(types)) {
        if (type_of(each) == "type_parameter") {
            next(out);
            out += parse::node_text(field(each, "name"), source);
        }
    }
    return out + ")";
}

/// `(int,ref string)`: a `ref`, `out` or `in` tells two methods apart, a name does not.
std::string csharp(TSNode method, std::string_view source) {
    std::string out = "(";
    auto children = parse::children(field(method, "parameters"));
    for (auto it = children.begin(); it != children.end(); ++it) {
        const TSNode child = *it;
        const char* const of = it.field();
        if (of != nullptr && std::string_view(of) == "type") { // `params int[] all`
            next(out);
            add(out, parse::node_text(child, source));
        } else if (type_of(child) == "parameter") {
            next(out);
            for (const TSNode part : parse::named_children(child)) {
                const auto text = parse::node_text(part, source);
                if (type_of(part) == "modifier" &&
                    (text == "ref" || text == "out" || text == "in")) {
                    out += text;
                    out += ' ';
                }
            }
            const auto type = field(child, "type");
            if (ts_node_is_null(type)) {
                return {};
            }
            add(out, parse::node_text(type, source));
        }
    }
    return out + ")";
}

/// `(Int,vararg String)`.
std::string kotlin(TSNode function, std::string_view source) {
    TSNode list{};
    for (const TSNode part : parse::named_children(function)) {
        list = type_of(part) == "function_value_parameters" ? part : list;
    }
    if (ts_node_is_null(list)) {
        return {};
    }
    std::string out = "(";
    bool many = false;
    for (const TSNode child : parse::named_children(list)) {
        if (type_of(child) == "parameter_modifiers") {
            many = parse::node_text(child, source).find("vararg") != std::string_view::npos;
        } else if (type_of(child) == "parameter") {
            const auto text = parse::node_text(child, source);
            const auto colon = text.find(':');
            if (colon == std::string_view::npos) {
                return {};
            }
            next(out);
            out += many ? "vararg " : "";
            add(out, text.substr(colon + 1));
            many = false;
        }
    }
    return out + ")";
}

/// `(suspend Box.()->Unit)`, the function type that `typealias Fill = suspend Box.() -> Unit`
/// names; empty for any other alias.
std::string kotlin_alias(TSNode alias, std::string_view source) {
    const auto text = parse::node_text(alias, source);
    const auto equals = text.find('=');
    if (equals == std::string_view::npos || text.find("->", equals) == std::string_view::npos) {
        return {};
    }
    std::string out = "(";
    add(out, text.substr(equals + 1));
    return out + ")";
}

/// `(to:Int,_:String)`: what a call has to write before an argument is part of the name. Behind it,
/// where a call may leave one out, a mark for each: `(to:Int,_:String)#.=` of `_ s: String = ""`.
std::string swift(TSNode function, std::string_view source) {
    std::string out = "(";
    std::string defaults;
    for (const TSNode child : parse::children(function)) {
        if (type_of(child) == "=" && !defaults.empty()) { // beside what it is the default of
            defaults.back() = kByDefault;
        }
        if (type_of(child) != "parameter") {
            continue;
        }
        defaults += '.';
        const auto text = parse::node_text(child, source);
        const auto colon = text.find(':');
        const auto outer = field(child, "external_name");
        const auto label = ts_node_is_null(outer) ? field(child, "name") : outer;
        if (colon == std::string_view::npos || ts_node_is_null(label)) {
            return {};
        }
        next(out);
        add(out, parse::node_text(label, source));
        out += ':';
        add(out, text.substr(colon + 1));
    }
    out += ')';
    return defaults.find(kByDefault) == std::string::npos ? out : out + kAccepts + defaults;
}

/// Adds the types of Go's `(a, b int, rest ...string)`: `(int,int,...string)`.
void add_go_list(std::string& out, TSNode list, std::string_view source) {
    out += '(';
    for (const TSNode child : parse::named_children(list)) {
        const auto kind = type_of(child);
        if (kind != "parameter_declaration" && kind != "variadic_parameter_declaration") {
            continue;
        }
        std::uint32_t names = 0;
        auto parts = parse::children(child);
        for (auto it = parts.begin(); it != parts.end(); ++it) {
            const char* const of = it.field();
            names += of != nullptr && std::string_view(of) == "name" ? 1U : 0U;
        }
        const auto type = text_of(field(child, "type"), source);
        for (std::uint32_t i = 0; i < std::max(names, 1U) && out.size() <= kLongestList; ++i) {
            next(out);
            out += kind.starts_with("variadic") ? "..." : "";
            add(out, type);
        }
    }
    out += ')';
}

/// `(context.Context,int)(error)`: what Go tells two function types apart by.
std::string go(TSNode method, std::string_view source) {
    const auto parameters = field(method, "parameters");
    if (ts_node_is_null(parameters)) {
        return {};
    }
    std::string out;
    add_go_list(out, parameters, source);
    const auto result = field(method, "result");
    if (type_of(result) == "parameter_list") {
        add_go_list(out, result, source);
        return out;
    }
    out += '(';
    if (!ts_node_is_null(result)) {
        add(out, parse::node_text(result, source));
    }
    return out + ")";
}

/// The `impl` that `item` is written in, or null.
TSNode impl_around(TSNode item) {
    const auto body = parse::parent_of(item);
    const auto around = type_of(body) == "declaration_list" ? parse::parent_of(body) : TSNode{};
    return type_of(around) == "impl_item" ? around : TSNode{};
}

/// `impl Store` and `impl<T> Store<T>` are for every `Store`; `impl Store<u8>` and
/// `impl<T: Copy> Store<T>` for some, and any other has not what they define.
bool for_every_value(TSNode impl, std::string_view source) {
    for (const TSNode part : parse::named_children(impl)) {
        if (type_of(part) == "where_clause") {
            return false;
        }
    }
    std::vector<std::string_view> free;
    if (const auto list = field(impl, "type_parameters"); !ts_node_is_null(list)) {
        for (const TSNode parameter : parse::named_children(list)) {
            if (type_of(parameter) == "type_parameter" &&
                ts_node_is_null(field(parameter, "bounds"))) {
                free.push_back(text_of(field(parameter, "name"), source));
            }
        }
    }
    const auto type = field(impl, "type");
    if (type_of(type) != "generic_type") {
        return true;
    }
    for (const TSNode argument : parse::named_children(field(type, "type_arguments"))) {
        const auto at = std::ranges::find(free, parse::node_text(argument, source));
        if (at != free.end()) {
            free.erase(at); // `Store<T, T>` is for some again
        } else if (type_of(argument) != "lifetime") {
            return false;
        }
    }
    return true;
}

/// How a Rust method takes its value: `(self)`, `(&self)`, `(&mut self)`; `()` when it takes
/// none. Empty where `self` has another type (`self: Box<Self>`), and for a method that not
/// every value of the type has.
std::string rust(TSNode function, std::string_view source) {
    if (const auto impl = impl_around(function); !ts_node_is_null(impl) &&
                                                 ts_node_is_null(field(impl, "trait")) &&
                                                 !for_every_value(impl, source)) {
        return {};
    }
    for (const TSNode child : parse::named_children(field(function, "parameters"))) {
        const auto kind = type_of(child);
        if (ts_node_is_extra(child) || kind == "attribute_item") {
            continue;
        }
        if (kind == "self_parameter") {
            bool borrowed = false;
            bool changed = false;
            for (const TSNode part : parse::children(child)) {
                borrowed = borrowed || type_of(part) == "&";
                changed = changed || type_of(part) == "mutable_specifier";
            }
            return !borrowed ? "(self)" : changed ? "(&mut self)" : "(&self)";
        }
        const auto text = parse::node_text(child, source);
        const auto name = text.substr(0, text.find(':'));
        const bool typed_self = name.find("self") != std::string_view::npos;
        return typed_self ? std::string{} : "()";
    }
    return "()";
}

} // namespace

bool told_by_parameters(std::string_view language, DefKind kind) {
    const bool kotlin = language == "kotlin";
    return kind == DefKind::method || (callable(kind) && (kotlin || language == "swift")) ||
           (kind == DefKind::type && kotlin) || (names_type(kind) && language == "csharp");
}

std::string parameters_of(std::string_view language, TSNode method, std::string_view source,
                          std::uint32_t at) {
    const auto kind = type_of(method);
    std::string out;
    if (language == "java" && kind == "method_declaration") {
        out = java_parameters(method, source);
    } else if (language == "csharp" && kind == "method_declaration") {
        out = csharp(method, source);
    } else if (language == "csharp") {
        out = csharp_types(method, source);
    } else if (language == "kotlin" && kind == "function_declaration") {
        out = kotlin(method, source);
    } else if (language == "kotlin" && kind == "type_alias") {
        out = kotlin_alias(method, source);
    } else if (language == "swift" &&
               (kind.ends_with("function_declaration") || kind == "init_declaration")) {
        out = swift(method, source);
    } else if (language == "go" && kind.starts_with("method_")) {
        out = go(method, source);
    } else if (language == "rust" && kind.starts_with("function_")) {
        out = rust(method, source);
    } else if (language == "typescript" || language == "tsx") {
        out = typescript_parameters(method, source, at);
        const auto accepts = typescript_accepts(method, source);
        out = out.size() > kLongestList ? std::string{} : out;
        return accepts && accepts->size() <= kLongestList ? out + kAccepts + *accepts : out;
    }
    return out.size() > kLongestList ? std::string{} : out;
}

std::string stated_type(std::string_view language, TSNode item, std::string_view source) {
    if (language != "typescript" && language != "tsx") {
        return std::string(rust_aliased(item, source));
    }
    auto itself = typescript_typeof(item, source);
    return itself.empty() ? typescript_guard(item, source) : itself;
}

Modifiers cpp_virtual(TSNode method, std::string_view source) {
    Modifiers out = 0;
    const auto declares = [](TSNode node) { // `virtual operator bool() const`
        return type_of(node).ends_with("_declarator") || type_of(node) == "operator_cast";
    };
    auto holder = method;
    while (declares(holder)) {
        holder = parse::parent_of(holder);
    }
    if (ts_node_is_null(holder)) {
        return out;
    }
    for (const TSNode child : parse::children(holder)) {
        if (type_of(child) == "virtual") {
            out |= modifier::virtual_;
        }
    }
    auto function = declares(method) ? method : field_of(method, Field::declarator);
    while (!ts_node_is_null(function) && !type_of(function).ends_with("function_declarator")) {
        const auto inner = field_of(function, Field::declarator);
        // The one of `int& at() override` has no name in the grammar.
        function = ts_node_is_null(inner) && type_of(function).ends_with("reference_declarator")
                       ? ts_node_named_child(function, 0)
                       : inner;
    }
    if (ts_node_is_null(function)) {
        return out;
    }
    for (const TSNode child : parse::named_children(function)) {
        if (type_of(child) == "virtual_specifier") {
            out |=
                parse::node_text(child, source) == "final" ? modifier::final_ : modifier::override_;
        }
    }
    // `void f() final;` overrides: only a virtual function can be the last one.
    if ((out & (modifier::final_ | modifier::virtual_)) == modifier::final_) {
        out |= modifier::override_;
    }
    return out;
}

bool narrowed(TSNode item, TSNode receiver, std::string_view source) {
    std::vector<std::string_view> own; // `T` of `<T>`; one of `<T : Size>` narrows it too
    for (const TSNode part : parse::named_children(item)) {
        if (type_of(part) == "type_parameters") {
            for (const TSNode each : parse::named_children(part)) {
                own.push_back(parse::node_text(each, source));
            }
        }
    }
    const auto text = parse::node_text(receiver, source);
    const auto open = text.find('<');
    if (open == std::string_view::npos) {
        return false;
    }
    auto rest = text.substr(open + 1, text.rfind('>') - open - 1);
    while (!rest.empty()) {
        const auto cut = rest.find(',');
        auto each = rest.substr(0, cut);
        each.remove_prefix(std::min(each.find_first_not_of(" \t\r\n"), each.size()));
        each = each.substr(0, each.find_last_not_of(" \t\r\n") + 1);
        if (each != "*" && std::ranges::find(own, each) == own.end()) {
            return true;
        }
        rest.remove_prefix(cut == std::string_view::npos ? rest.size() : cut + 1);
    }
    return false;
}

std::string receiver_of(std::string_view language, DefKind kind, TSNode item, TSNode named,
                        std::string_view source) {
    if (!ts_node_is_null(named)) {
        const auto text = parse::node_text(named, source);
        // Kotlin's `List<Id>` is a List.
        return std::string(language == "kotlin" ? text.substr(0, text.find('<')) : text);
    }
    if (kind == DefKind::function && holds_scripts(language)) {
        return given_object(item, source);
    }
    const auto impl = language == "rust" ? impl_around(item) : TSNode{};
    if (ts_node_is_null(impl)) {
        return {};
    }
    auto trait = field(impl, "trait");
    if (type_of(trait) == "generic_type") {
        trait = field(trait, "type");
    }
    std::string out;
    if (!ts_node_is_null(trait)) {
        add(out, parse::node_text(trait, source));
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
