#include "engine/plugin/compile_rules.hpp"

#include <algorithm>
#include <charconv>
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
    const auto it = std::find(names.begin(), names.end(), name);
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
    if (const std::string* suffix = string_at(*table, "setter_suffix")) {
        out.setter_suffix = *suffix;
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

template <std::size_t N>
std::uint8_t mask_of(const std::array<std::string_view, N>& names,
                     const std::vector<std::string>& values) {
    std::uint8_t out = 0;
    for (const std::string& v : values) {
        out |= static_cast<std::uint8_t>(1U << index_of(names, v));
    }
    return out;
}

ReceiverTable receivers(const Table& root, std::string_view source) {
    ReceiverTable out;
    const Table* table = table_at(root, "receivers");
    if (table == nullptr) {
        return out;
    }
    out.member_access = mask_of(member_access_names, strings_at(*table, "member_access"));
    out.constructions = mask_of(construction_names, strings_at(*table, "constructions"));
    const auto bit = [](std::string_view name) {
        return static_cast<std::uint8_t>(1U << index_of(construction_names, std::string(name)));
    };
    if ((out.constructions & bit("any_case_literal")) != 0 &&
        (out.constructions & bit("literal")) == 0) {
        fail_at(source, "receivers.constructions", "has \"any_case_literal\" without \"literal\"",
                "add \"literal\": any_case_literal only widens which names a literal accepts");
    }
    if (const std::string* d = string_at(*table, "declarations")) {
        out.declarations = index_of(declaration_order_names, *d);
    }
    if (const Tree* b = table->find("implicit_self")) {
        out.implicit_self = std::get<bool>(b->value);
    }
    if (const Tree* b = table->find("directory_package")) {
        out.directory_package = std::get<bool>(b->value);
    }
    if (const Tree* b = table->find("members_only")) {
        out.members_only = std::get<bool>(b->value);
    }
    if (const std::string* u = string_at(*table, "unseen_names")) {
        out.unseen_names = index_of(unseen_names_names, *u);
    }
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

std::string text_at(const Table& table, std::string_view key) {
    const std::string* value = string_at(table, key);
    return value == nullptr ? std::string() : *value;
}

bool flag_at(const Table& table, std::string_view key) {
    const Tree* value = table.find(key);
    return value != nullptr && std::get<bool>(value->value);
}

TypeRuleTables types(const Table& table, std::string_view source) {
    TypeRuleTables out;
    out.style = text_at(table, "style");
    out.nullish = strings_at(table, "nullish");
    out.opaque = strings_at(table, "opaque");
    out.array_type = text_at(table, "array_type");
    out.promise_type = text_at(table, "promise_type");
    out.primitives = strings_at(table, "primitives");
    out.optional_type = text_at(table, "optional_type");
    out.union_type = text_at(table, "union_type");
    out.closed_classes = flag_at(table, "closed_classes");
    out.object_members = strings_at(table, "object_members");
    out.strict_arity = flag_at(table, "strict_arity");
    out.nested_types = text_at(table, "nested_types");
    out.open_classes = flag_at(table, "open_classes");
    out.agreeing_writes = flag_at(table, "agreeing_writes");
    out.self_calls = flag_at(table, "self_calls");
    out.constructor = text_at(table, "constructor");
    out.class_factories = strings_at(table, "class_factories");
    out.visibility_calls = strings_at(table, "visibility_calls");
    out.ancestor_calls = strings_at(table, "ancestor_calls");
    out.never = strings_at(table, "never");
    out.returns_receiver = strings_at(table, "returns_receiver");
    out.rebinds_self = strings_at(table, "rebinds_self");
    out.implicit_parameters = strings_at(table, "implicit_parameters");
    out.static_receivers = flag_at(table, "static_receivers");
    out.bare_members = flag_at(table, "bare_members");
    out.self_name = text_at(table, "self_name");
    out.properties_apart = flag_at(table, "properties_apart");
    for (const Table* a : tables_at(table, "attributes")) {
        out.attributes.push_back({.call = text_at(*a, "call"),
                                  .prefix = text_at(*a, "prefix"),
                                  .reads = flag_at(*a, "reads"),
                                  .writes = flag_at(*a, "writes")});
    }
    const auto nodes = tables_at(table, "nodes");
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const Table& n = *nodes[i];
        TypeNodeRule rule{.node = text_at(n, "node"),
                          .role = text_at(n, "role"),
                          .form = text_at(n, "form"),
                          .type = text_at(n, "type"),
                          .name = text_at(n, "name"),
                          .annotation = text_at(n, "annotation"),
                          .value = text_at(n, "value"),
                          .names = text_at(n, "names"),
                          .values = text_at(n, "values"),
                          .local_under = text_at(n, "local_under"),
                          .parameters = text_at(n, "parameters"),
                          .result = text_at(n, "result"),
                          .body = text_at(n, "body"),
                          .type_parameters = text_at(n, "type_parameters"),
                          .object = text_at(n, "object"),
                          .property = text_at(n, "property"),
                          .callee = text_at(n, "callee"),
                          .arguments = text_at(n, "arguments"),
                          .field = text_at(n, "field"),
                          .key = text_at(n, "key"),
                          .shorthand = text_at(n, "shorthand"),
                          .extends = text_at(n, "extends"),
                          .modifier = text_at(n, "modifier"),
                          .present = text_at(n, "present"),
                          .absent = text_at(n, "absent"),
                          .operators = strings_at(n, "operators"),
                          .alternatives = strings_at(n, "alternatives"),
                          .assign = flag_at(n, "assign"),
                          .optional = flag_at(n, "optional"),
                          .method = flag_at(n, "method"),
                          .isolated = flag_at(n, "isolated"),
                          .constant = flag_at(n, "constant"),
                          .mixin = flag_at(n, "mixin"),
                          .block = flag_at(n, "block")};
        if (rule.role == "literal" && !rule.value.empty() &&
            rule.value.find_first_not_of("0123456789") != std::string::npos) {
            fail_at(source, item_key("types.nodes", i) + ".value",
                    "is \"" + rule.value +
                        "\", not the greatest number a literal of this row holds",
                    "spell it in decimal digits, e.g. \"2147483647\"");
        }
        if (rule.role == "literal" && !rule.value.empty()) {
            std::uint64_t bound = 0;
            const auto* end = rule.value.data() + rule.value.size();
            if (std::from_chars(rule.value.data(), end, bound).ec != std::errc{}) {
                fail_at(source, item_key("types.nodes", i) + ".value",
                        "is \"" + rule.value + "\", more than 64 bits hold",
                        "give a bound of at most \"" +
                            std::to_string(std::numeric_limits<std::uint64_t>::max()) + "\"");
            }
        }
        if ((rule.role == "member" || rule.role == "call") && rule.optional &&
            out.nullish.empty()) {
            fail_at(
                source, item_key("types.nodes", i) + ".optional",
                "is true, but types.nullish lists no type for a safe call to give",
                R"(list the language's null in types.nullish, e.g. { "null" }, or drop optional)");
        }
        if (rule.role == "branch" && !rule.value.empty() && rule.alternatives.empty()) {
            fail_at(source, item_key("types.nodes", i) + ".value",
                    "is a branch's value where the first of its `alternatives` is absent, and "
                    "the row lists none",
                    "list the alternatives, or drop `value`");
        }
        for (std::size_t k = 0; k < i; ++k) {
            const auto& other = out.nodes[k];
            const bool operators = (other.role == "operator" && rule.role == "operator") ||
                                   (other.role == "literal" && rule.role == "literal");
            const bool annotation = (other.role == "annotation") != (rule.role == "annotation");
            if (other.node == rule.node && !operators && !annotation) {
                fail_at(source, item_key("types.nodes", i) + ".node",
                        "repeats node type \"" + rule.node + "\" (also " +
                            item_key("types.nodes", k) + ")",
                        "give each node type one row (`operator` and `literal` rows may share "
                        "one, and one `annotation` row may sit beside another)");
            }
        }
        out.nodes.push_back(std::move(rule));
    }
    const auto metatables = tables_at(table, "metatables");
    for (std::size_t i = 0; i < metatables.size(); ++i) {
        out.metatables.push_back({.call = text_at(*metatables[i], "call"),
                                  .argument = argument_index(*metatables[i], "argument", 2, source,
                                                             item_key("types.metatables", i))});
    }
    return out;
}

} // namespace

Rules compile_rules(const Table& root, std::string_view source) {
    Rules rules;
    rules.extraction = extraction(root, source);
    rules.scopes = scopes(root);
    rules.imports = imports(root, source);
    rules.receivers = receivers(root, source);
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
    if (const Table* t = table_at(root, "types")) {
        rules.types = types(*t, source);
    }
    return rules;
}

} // namespace ulsp::plugin
