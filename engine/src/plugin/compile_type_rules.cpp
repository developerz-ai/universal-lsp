// The `types` table of a plugin (docs/plugins/schema.md), as analysis/types reads it.
#include "plugin/compile_parts.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <system_error>

namespace ulsp::plugin {

std::string item_key(std::string_view list, std::size_t index) {
    return std::string(list) + "[" + std::to_string(index + 1) + "]";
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

namespace {

std::string text_at(const Table& table, std::string_view key) {
    const std::string* value = string_at(table, key);
    return value == nullptr ? std::string() : *value;
}

bool flag_at(const Table& table, std::string_view key) {
    const Tree* value = table.find(key);
    return value != nullptr && std::get<bool>(value->value);
}

/// A name alone: `Arc`, `map`, `#pair`, `[]`, and no path to it, no call of it.
bool bare(std::string_view name) {
    return !name.empty() && name.find_first_of("(): .\\<") == std::string_view::npos;
}

/// `map`, or `map_or:2`: a method, and which argument its function is where that is not the first.
bool method_and_place(std::string_view entry) {
    const auto colon = entry.find(':');
    const bool placed = colon == std::string_view::npos ||
                        (colon + 2 == entry.size() && entry.back() >= '2' && entry.back() <= '9');
    return placed && bare(entry.substr(0, colon));
}

/// What a row spells otherwise than code does is never found, and nothing says so.
void check_names(const TypeWrapperRule& rule, std::string_view source, const std::string& row) {
    const auto at = [&](std::string_view key, std::size_t i) {
        return row + "." + item_key(key, i);
    };
    for (std::size_t i = 0; i < rule.types.size(); ++i) {
        if (!bare(rule.types[i])) {
            fail_at(source, at("types", i),
                    "is \"" + rule.types[i] + "\", and a type is looked up by its name alone",
                    R"(write the name without its path or its arguments, e.g. "Arc")");
        }
    }
    for (std::size_t i = 0; i < rule.passes.size(); ++i) {
        if (!method_and_place(rule.passes[i])) {
            fail_at(source, at("passes", i),
                    "is \"" + rule.passes[i] + "\", not a method that is given a function",
                    R"(write its name, "map", or "map_or:2" where the function is its second )"
                    "argument (2 to 9: the first goes without saying)");
        }
    }
    for (std::size_t i = 0; i < rule.wraps.size(); ++i) {
        if (!bare(rule.wraps[i])) {
            fail_at(source, at("wraps", i), "is \"" + rule.wraps[i] + "\", not a method's name",
                    R"(write the name alone, e.g. "new")");
        }
    }
}

std::vector<TypeWrapperRule> wrappers(const Table& table, std::string_view source) {
    std::vector<TypeWrapperRule> out;
    const auto rows = tables_at(table, "wrappers");
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Table& w = *rows[i];
        TypeWrapperRule rule{
            .types = strings_at(w, "types"),
            .argument = argument_index(w, "argument", 1, source, item_key("types.wrappers", i)),
            .gives = strings_at(w, "gives"),
            .keeps = strings_at(w, "keeps"),
            .makes = {},
            .passes = strings_at(w, "passes"),
            .wraps = strings_at(w, "wraps"),
            .through = flag_at(w, "through")};
        for (const Table* m : tables_at(w, "makes")) {
            rule.makes.push_back({.type = text_at(*m, "type"), .by = strings_at(*m, "by")});
        }
        check_names(rule, source, item_key("types.wrappers", i));
        out.push_back(std::move(rule));
    }
    const auto listed = [&](std::string_view type) {
        return std::ranges::count_if(out, [&](const TypeWrapperRule& w) {
            return std::ranges::find(w.types, type) != w.types.end();
        });
    };
    for (std::size_t i = 0; i < out.size(); ++i) {
        for (const auto& type : out[i].types) {
            if (listed(type) > 1) {
                fail_at(source, item_key("types.wrappers", i) + ".types",
                        "names \"" + type + "\", which another row names too",
                        "give each type one row");
            }
        }
        for (const auto& m : out[i].makes) {
            if (listed(m.type) == 0) {
                fail_at(source, item_key("types.wrappers", i) + ".makes[].type",
                        "is \"" + m.type + "\", which no row of types.wrappers names",
                        "add a row for it, or drop this one");
            }
        }
    }
    return out;
}

} // namespace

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
    out.library_self = strings_at(table, "library_self");
    out.implicit_parameters = strings_at(table, "implicit_parameters");
    out.static_receivers = flag_at(table, "static_receivers");
    out.bare_members = flag_at(table, "bare_members");
    out.self_name = text_at(table, "self_name");
    out.properties_apart = flag_at(table, "properties_apart");
    out.doc_types = flag_at(table, "doc_types");
    out.self_type = text_at(table, "self_type");
    out.wrappers = wrappers(table, source);
    for (const Table* a : tables_at(table, "attributes")) {
        out.attributes.push_back({.call = text_at(*a, "call"),
                                  .prefix = text_at(*a, "prefix"),
                                  .reads = flag_at(*a, "reads"),
                                  .writes = flag_at(*a, "writes")});
    }
    for (const Table* m : tables_at(table, "mutating")) {
        out.mutating.push_back({.type = text_at(*m, "type"), .methods = strings_at(*m, "methods")});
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
        if (rule.role == "unwrap" && rule.type.empty()) {
            fail_at(source, item_key("types.nodes", i) + ".type",
                    "is missing, and an `unwrap` row says by it how the value is taken",
                    R"(name the syntax as types.wrappers[].gives does, e.g. type = "?")");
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

} // namespace ulsp::plugin
