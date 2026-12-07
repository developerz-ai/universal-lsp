#include "engine/plugin/compile_rules.hpp"

#include <algorithm>
#include <limits>
#include <span>

namespace ulsp::plugin {
namespace {

std::string item_key(std::string_view list, std::size_t index) {
    return std::string(list) + "[" + std::to_string(index + 1) + "]";
}

/// Index of `name` in `names`; the schema already refused anything else.
template <class Enum, std::size_t N>
Enum enum_of(const std::array<std::string_view, N>& names, const std::string& name) {
    const auto* it = std::find(names.begin(), names.end(), name);
    return static_cast<Enum>(it - names.begin());
}

/// A 1-based argument index, defaulted when absent.
std::uint32_t argument_index(const Table& table, std::string_view field, std::uint32_t fallback,
                             std::string_view source, const std::string& key) {
    const auto value = integer_at(table, field);
    if (!value.has_value()) {
        return fallback;
    }
    if (*value < 1 || *value > std::numeric_limits<std::uint16_t>::max()) {
        fail_at(source, key + "." + std::string(field),
                "is " + std::to_string(*value) + ", not an argument position",
                "count arguments from 1, as Lua does");
    }
    return static_cast<std::uint32_t>(*value);
}

std::uint8_t index_of(std::span<const std::string_view> names, const std::string& name) {
    return static_cast<std::uint8_t>(std::find(names.begin(), names.end(), name) - names.begin());
}

ExtractionTable extraction(const Table& root, std::string_view source) {
    ExtractionTable out;
    const Table* table = table_at(root, "extraction");
    if (table == nullptr) {
        return out;
    }
    if (const std::string* q = string_at(*table, "qualifier")) {
        if (q->empty()) {
            fail_at(
                source, "extraction.qualifier", "is empty",
                R"(write the separator of qualified names, e.g. "::", or leave it out for ".")");
        }
        out.qualifier = *q;
    }
    const auto keywords = tables_at(*table, "keywords");
    for (std::size_t i = 0; i < keywords.size(); ++i) {
        KeywordToken k{
            .token = *string_at(*keywords[i], "token"), .visibility = {}, .modifiers = 0};
        if (const std::string* v = string_at(*keywords[i], "visibility")) {
            k.visibility = index_of(visibility_names, *v);
        }
        for (const std::string& m : strings_at(*keywords[i], "modifiers")) {
            k.modifiers |= static_cast<std::uint16_t>(1U << index_of(modifier_names, m));
        }
        if (!k.visibility.has_value() && k.modifiers == 0) {
            fail_at(source, item_key("extraction.keywords", i),
                    "sets neither visibility nor modifiers",
                    R"(add visibility = "public" or modifiers = { "static" }, or remove it)");
        }
        out.keywords.push_back(std::move(k));
    }
    out.wrappers = strings_at(*table, "wrappers");
    if (const std::string* nv = string_at(*table, "name_visibility")) {
        out.name_visibility = index_of(name_visibility_names, *nv);
    }
    return out;
}

ScopeRules scopes(const Table& root) {
    ScopeRules out;
    const Table* table = table_at(root, "scopes");
    if (table == nullptr) {
        return out;
    }
    out.scope_nodes = strings_at(*table, "scopes");
    out.reference_nodes = strings_at(*table, "references");
    for (const Table* def : tables_at(*table, "definitions")) {
        const std::string* name = string_at(*def, "name");
        out.definitions.push_back(
            {.node = *string_at(*def, "node"),
             .name_field = name == nullptr ? "name" : *name,
             .kind = enum_of<DefinitionKind>(definition_kind_names, *string_at(*def, "kind"))});
    }
    return out;
}

ImportResolver resolver(const Table& table, std::string_view source, const std::string& key) {
    ImportResolver out;
    out.kind = enum_of<ResolverKind>(resolver_kind_names, *string_at(table, "kind"));
    const auto fn = function_at(table, "fn");
    if (out.kind == ResolverKind::callback) {
        if (!fn.has_value()) {
            fail_at(source, key + ".fn", "is required when kind = \"callback\"",
                    "add fn = function(spec, importing_file) ... end");
        }
        out.callback = CallbackRef{fn.value().slot};
    } else if (fn.has_value()) {
        fail_at(source, key + ".fn",
                "is only read when kind = \"callback\", but kind is \"" +
                    *string_at(table, "kind") + "\"",
                "remove fn, or set kind = \"callback\"");
    }
    if (const std::string* sep = string_at(table, "separator")) {
        if (out.kind != ResolverKind::module && out.kind != ResolverKind::relative) {
            fail_at(source, key + ".separator",
                    R"(is only read when kind = "module" or "relative")",
                    R"(remove separator, or set kind = "module")");
        }
        out.separator = *sep;
    }
    if (out.kind == ResolverKind::module && out.separator.empty()) {
        fail_at(source, key + ".separator", "is required when kind = \"module\"",
                "add separator = \".\" (or the language's module separator)");
    }
    out.roots = strings_at(table, "roots");
    if (out.roots.empty() &&
        (out.kind == ResolverKind::rooted || out.kind == ResolverKind::module)) {
        out.roots.emplace_back();
    }
    out.suffixes = strings_at(table, "suffixes");
    return out;
}

ImportRules imports(const Table& root, std::string_view source) {
    ImportRules out;
    const Table* table = table_at(root, "imports");
    if (table == nullptr) {
        return out;
    }
    out.calls = strings_at(*table, "calls");
    out.nodes = strings_at(*table, "nodes");
    if (const Tree* w = table->find("wildcard")) {
        out.wildcard = std::get<bool>(w->value);
    }
    const auto list = tables_at(*table, "resolvers");
    for (std::size_t i = 0; i < list.size(); ++i) {
        out.resolvers.push_back(resolver(*list[i], source, item_key("imports.resolvers", i)));
    }
    return out;
}

std::vector<FrameworkRules> frameworks(const Table& root, std::string_view source) {
    std::vector<FrameworkRules> out;
    const auto list = tables_at(root, "frameworks");
    for (std::size_t i = 0; i < list.size(); ++i) {
        FrameworkRules fw{.name = *string_at(*list[i], "name"),
                          .detect = strings_at(*list[i], "detect"),
                          .routes = {}};
        const auto routes = tables_at(*list[i], "routes");
        for (std::size_t r = 0; r < routes.size(); ++r) {
            const std::string key = item_key(item_key("frameworks", i) + ".routes", r);
            const std::string* method = string_at(*routes[r], "method");
            RouteRule rule{
                .calls = strings_at(*routes[r], "calls"),
                .method = method == nullptr ? "ANY" : *method,
                .path_argument = argument_index(*routes[r], "path_argument", 1, source, key),
                .handler_argument = argument_index(*routes[r], "handler_argument", 2, source, key)};
            if (rule.path_argument == rule.handler_argument) {
                fail_at(source, key + ".handler_argument",
                        "is the same argument as path_argument (" +
                            std::to_string(rule.path_argument) + ")",
                        "point path_argument at the route string and handler_argument at the "
                        "handler");
            }
            fw.routes.push_back(std::move(rule));
        }
        out.push_back(std::move(fw));
    }
    return out;
}

CompletionRules completion(const Table& root) {
    CompletionRules out;
    const Table* table = table_at(root, "completion");
    if (table == nullptr) {
        return out;
    }
    out.keywords = strings_at(*table, "keywords");
    for (const Table* s : tables_at(*table, "snippets")) {
        const std::string* detail = string_at(*s, "detail");
        out.snippets.push_back({.label = *string_at(*s, "label"),
                                .body = *string_at(*s, "body"),
                                .detail = detail == nullptr ? "" : *detail});
    }
    return out;
}

std::vector<StringLiteralRule> string_literals(const Table& root, std::string_view source) {
    std::vector<StringLiteralRule> out;
    const auto list = tables_at(root, "string_literals");
    for (std::size_t i = 0; i < list.size(); ++i) {
        out.push_back(
            {.kind = enum_of<LiteralKind>(literal_kind_names, *string_at(*list[i], "kind")),
             .calls = strings_at(*list[i], "calls"),
             .argument =
                 argument_index(*list[i], "argument", 1, source, item_key("string_literals", i))});
    }
    return out;
}

} // namespace

Rules compile_rules(const Table& root, std::string_view source) {
    Rules rules;
    rules.extraction = extraction(root, source);
    rules.scopes = scopes(root);
    rules.imports = imports(root, source);
    if (const Table* t = table_at(root, "test_markers")) {
        rules.test_markers = {.files = strings_at(*t, "files"),
                              .calls = strings_at(*t, "calls"),
                              .function_prefixes = strings_at(*t, "function_prefixes"),
                              .annotations = strings_at(*t, "annotations")};
    }
    if (const Table* t = table_at(root, "entrypoints")) {
        rules.entrypoints = {.files = strings_at(*t, "files"),
                             .functions = strings_at(*t, "functions")};
    }
    rules.frameworks = frameworks(root, source);
    rules.completion = completion(root);
    rules.string_literals = string_literals(root, source);
    return rules;
}

} // namespace ulsp::plugin
