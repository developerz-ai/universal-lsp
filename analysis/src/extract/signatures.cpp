#include "signatures.hpp"

#include "analysis/extract/rules.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "java_parameters.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// A list longer than this is not kept: nobody tells two methods apart by it.
constexpr std::size_t kLongestList = 512;

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

std::string_view text_of(TSNode node, std::string_view source) {
    return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source);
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

/// `(to:Int,_:String)`: what a call has to write before an argument is part of the name.
std::string swift(TSNode function, std::string_view source) {
    std::string out = "(";
    for (const TSNode child : parse::named_children(function)) {
        if (type_of(child) != "parameter") {
            continue;
        }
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
    return out + ")";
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

/// The function a TypeScript definition is or holds: `const boot = (deps: Deps) => {}`; of a
/// member that is one, its type: `load: (id: Id) => Row`. Null for any other.
TSNode typescript_function(TSNode definition) {
    constexpr int kDeepest = 4;
    for (int i = 0; i < kDeepest && !ts_node_is_null(definition); ++i) {
        if (!ts_node_is_null(field(definition, "parameters"))) {
            return definition;
        }
        const auto kind = type_of(definition);
        const auto next = kind == "export_statement"        ? "declaration"
                          : kind == "assignment_expression" ? "right"
                          : kind == "property_signature"    ? "type"
                                                            : "value";
        auto inner = field(definition, next);
        if (kind == "type_annotation" || kind == "parenthesized_type" ||
            (kind.ends_with("_declaration") && ts_node_is_null(inner))) { // `const`, `let`
            inner = ts_node_named_child(definition, 0);
        }
        definition = inner;
    }
    return {};
}

/// Adds the type `node` spells as far as one name says whose members a value of it has, with
/// its first argument: `Deps` of `Deps | undefined`, `Partial<Deps>`, `Array<Rule>` of
/// `readonly Rule[]`; nothing for any other. `free`: the type parameters around it.
void add_typescript_type(std::string& out, TSNode node, std::string_view source,
                         const std::vector<std::pair<std::string_view, TSNode>>& free, int depth) {
    constexpr int kDeepest = 6;
    if (ts_node_is_null(node) || depth > kDeepest) {
        return;
    }
    const auto kind = type_of(node);
    const auto inside = [&](TSNode part) {
        add_typescript_type(out, part, source, free, depth + 1);
    };
    const auto listed = [&](TSNode part) {
        const auto before = out.size();
        inside(part);
        if (out.size() != before) {
            out.insert(before, "Array<") += '>';
        }
    };
    if (kind == "type_annotation" || kind == "parenthesized_type" || kind == "readonly_type") {
        inside(ts_node_named_child(node, 0));
    } else if (kind == "type_identifier" || kind == "nested_type_identifier") {
        const auto name = parse::node_text(node, source);
        const auto bound =
            std::ranges::find(free, name, [](const auto& each) { return each.first; });
        if (bound == free.end()) {
            add(out, name);
        } else if (!ts_node_is_null(bound->second)) { // `T extends Tool`
            add_typescript_type(out, ts_node_named_child(bound->second, 0), source, {}, depth + 1);
        }
    } else if (kind == "array_type") {
        listed(ts_node_named_child(node, 0));
    } else if (kind == "generic_type") {
        add(out, text_of(field(node, "name"), source));
        // What the library's may hand on (extract::Wrapped): of `Map<Key, Row>` not told, for
        // which of the two that is, the plugin's rules say.
        std::string first;
        bool told = true;
        std::size_t place = 0;
        for (const TSNode argument : parse::named_children(field(node, "type_arguments"))) {
            std::string spelled;
            add_typescript_type(spelled, argument, source, free, depth + 1);
            told = told && spelled.empty() == (place != 0);
            first = place++ == 0 ? spelled : first;
        }
        out += told && !first.empty() ? '<' + first + '>' : std::string{};
    } else if (kind == "union_type") { // left to right, two at a time
        std::vector<TSNode> parts;
        for (const TSNode part : parse::named_children(node)) {
            const auto text = parse::node_text(part, source);
            if (!ts_node_is_extra(part) && text != "undefined" && text != "null") {
                parts.push_back(part);
            }
        }
        if (parts.size() == 1) {
            inside(parts.front());
        }
    }
}

/// `(Deps,,Rule[])`: what each parameter's type is, where one name says it; empty where none does.
std::string typescript(TSNode definition, std::string_view source) {
    const auto function = typescript_function(definition);
    if (ts_node_is_null(function)) {
        return {};
    }
    std::vector<std::pair<std::string_view, TSNode>> free;
    for (auto around = function; !ts_node_is_null(around); around = parse::parent_of(around)) {
        const auto list = field(around, "type_parameters");
        if (ts_node_is_null(list)) {
            continue;
        }
        for (const TSNode each : parse::named_children(list)) {
            free.emplace_back(text_of(field(each, "name"), source), field(each, "constraint"));
        }
    }
    std::string out = "(";
    bool said = false;
    bool first = true;
    for (const TSNode parameter : parse::named_children(field(function, "parameters"))) {
        const auto name = field(parameter, "pattern");
        if (!type_of(parameter).ends_with("_parameter") || type_of(name) == "this") {
            continue; // `this: Till` is given by no call
        }
        out += first ? "" : ",";
        first = false;
        const auto before = out.size();
        add_typescript_type(out, field(parameter, "type"), source, free, 0);
        if (type_of(name) == "rest_pattern" && out.size() != before) {
            out.insert(before, "...");
        }
        said = said || out.size() != before;
    }
    return said ? out + ")" : std::string{};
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

std::string parameters_of(std::string_view language, TSNode method, std::string_view source) {
    const auto kind = type_of(method);
    std::string out;
    if (language == "java" && kind == "method_declaration") {
        out = java_parameters(method, source);
    } else if (language == "csharp" && kind == "method_declaration") {
        out = csharp(method, source);
    } else if (language == "kotlin" && kind == "function_declaration") {
        out = kotlin(method, source);
    } else if (language == "kotlin" && kind == "type_alias") {
        out = kotlin_alias(method, source);
    } else if (language == "swift" && kind.ends_with("function_declaration")) {
        out = swift(method, source);
    } else if (language == "go" && kind.starts_with("method_")) {
        out = go(method, source);
    } else if (language == "rust" && kind.starts_with("function_")) {
        out = rust(method, source);
    } else if (language == "typescript" || language == "tsx") {
        out = typescript(method, source);
    }
    return out.size() > kLongestList ? std::string{} : out;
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

std::string receiver_of(std::string_view language, TSNode item, TSNode named,
                        std::string_view source) {
    if (!ts_node_is_null(named)) {
        const auto text = parse::node_text(named, source);
        // Kotlin's `List<Id>` is a List.
        return std::string(language == "kotlin" ? text.substr(0, text.find('<')) : text);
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
