#include "engine/plugin/compile_rules.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <span>
#include <system_error>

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
    if (const std::string* q = string_at(*table, "module_qualifier")) {
        out.module_qualifier = *q;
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
            k.modifiers |= Modifiers{1} << index_of(modifier_names, m);
        }
        if (!k.visibility.has_value() && k.modifiers == 0) {
            fail_at(source, item_key("extraction.keywords", i),
                    "sets neither visibility nor modifiers",
                    R"(add visibility = "public" or modifiers = { "static" }, or remove it)");
        }
        out.keywords.push_back(std::move(k));
    }
    out.wrappers = strings_at(*table, "wrappers");
    out.provider_files = strings_at(*table, "provider_files");
    if (const std::string* nv = string_at(*table, "name_visibility")) {
        out.name_visibility = index_of(name_visibility_names, *nv);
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

Elsewhere elsewhere(const Table& receivers, std::string_view source) {
    Elsewhere out;
    const Table* table = table_at(receivers, "elsewhere");
    if (table == nullptr) {
        return out;
    }
    if (string_at(receivers, "family") == nullptr) {
        fail_at(source, "receivers.elsewhere", "says what a family sees, and there is no family",
                "add receivers.family, or remove receivers.elsewhere");
    }
    if (const std::string* c = string_at(*table, "file_class")) {
        out.file_class = *c;
    }
    if (const Tree* b = table->find("accessors")) {
        out.accessors = std::get<bool>(b->value);
    }
    out.instances = strings_at(*table, "instances");
    for (const Table* t : tables_at(*table, "types")) {
        out.types.push_back({.name = *string_at(*t, "name"), .names = strings_at(*t, "names")});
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
    out.constructors = strings_at(*table, "constructors");
    if (const std::string* separator = string_at(*table, "instance_separator")) {
        out.instance_separator = *separator;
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
    if (const Tree* b = table->find("callable_fields")) {
        out.callable_fields = std::get<bool>(b->value);
    }
    out.globals = strings_at(*table, "globals");
    if (const std::string* u = string_at(*table, "unseen_names")) {
        out.unseen_names = index_of(unseen_names_names, *u);
    }
    if (const std::string* f = string_at(*table, "family")) {
        out.family = *f;
    }
    out.elsewhere = elsewhere(*table, source);
    return out;
}

ReopenedTable reopened(const Table& root, std::string_view source) {
    ReopenedTable out;
    const Table* table = table_at(root, "reopened");
    if (table == nullptr) {
        return out;
    }
    for (const std::string& kind : strings_at(*table, "kinds")) {
        out.kinds.push_back(enum_of<DefinitionKind>(definition_kind_names, kind));
    }
    out.apart_by = mask_of(apart_by_names, strings_at(*table, "apart_by"));
    out.package_files = strings_at(*table, "package_files");
    for (std::size_t i = 0; i < out.package_files.size(); ++i) {
        const std::string& name = out.package_files[i];
        if (name.empty() || name == "*" || name.find('/') != std::string::npos ||
            name.find('*', 1) != std::string::npos) {
            fail_at(source, item_key("reopened.package_files", i),
                    "is \"" + name + "\", not the name of a file",
                    R"(write a name, "Gemfile", or how one ends, "*.gemspec")");
        }
    }
    if (const Tree* b = table->find("nested_packages")) {
        out.nested_packages = std::get<bool>(b->value);
    }
    return out;
}

ImportRules imports(const Table& root, std::string_view source) {
    ImportRules out;
    const Table* table = table_at(root, "imports");
    if (table == nullptr) {
        return out;
    }
    if (const Tree* w = table->find("wildcard")) {
        out.wildcard = std::get<bool>(w->value);
    }
    const auto list = tables_at(*table, "resolvers");
    for (std::size_t i = 0; i < list.size(); ++i) {
        out.resolvers.push_back(resolver(*list[i], source, item_key("imports.resolvers", i)));
    }
    return out;
}

AutoloadRules autoload(const Table& root) {
    const Table* table = table_at(root, "autoload");
    if (table == nullptr) {
        return {};
    }
    return {.suffix = *string_at(*table, "suffix"),
            .application = *string_at(*table, "application"),
            .parts = strings_at(*table, "parts"),
            .roots = strings_at(*table, "roots"),
            .load_path = strings_at(*table, "load_path")};
}

AssociationRules associations(const Table& root, std::string_view source) {
    AssociationRules out;
    const Table* table = table_at(root, "associations");
    if (table == nullptr) {
        return out;
    }
    out.models = strings_at(*table, "models");
    const auto endings = tables_at(*table, "singular");
    for (std::size_t i = 0; i < endings.size(); ++i) {
        out.singular.push_back(
            {.many = *string_at(*endings[i], "many"), .one = *string_at(*endings[i], "one")});
        for (std::size_t before = 0; before < i; ++before) {
            if (out.singular[i].many.ends_with(out.singular[before].many)) {
                fail_at(source, item_key("associations.singular", i) + ".many",
                        "is \"" + out.singular[i].many + "\", which \"" +
                            out.singular[before].many + "\" before it always takes",
                        "put the longer ending first");
            }
        }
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

std::string text_at(const Table& table, std::string_view key) {
    const std::string* value = string_at(table, key);
    return value == nullptr ? std::string() : *value;
}

bool flag_at(const Table& table, std::string_view key) {
    const Tree* value = table.find(key);
    return value != nullptr && std::get<bool>(value->value);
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

EntrypointRules entrypoints(const Table& table) {
    EntrypointRules out;
    out.files = strings_at(table, "files");
    out.functions = strings_at(table, "functions");
    if (const Table* named = table_at(table, "named")) {
        out.named_files = strings_at(*named, "files");
        out.named_marks = strings_at(*named, "marks");
    }
    out.private_decorators = strings_at(table, "private_decorators");
    return out;
}

TestRules tests(const Table& table, std::string_view source) {
    TestRules out;
    if (table.find("files") != nullptr) {
        out.files = strings_at(table, "files");
    }
    const auto given = tables_at(table, "given");
    for (std::size_t i = 0; i < given.size(); ++i) {
        GivenRule rule{.files = strings_at(*given[i], "files"),
                       .functions = strings_at(*given[i], "functions"),
                       .to = enum_of<GivenTo>(given_to_names, *string_at(*given[i], "to"))};
        if (rule.files.empty() && rule.functions.empty()) {
            fail_at(source, item_key("tests.given", i), "names neither files nor functions",
                    R"(add files = { "conftest.py" } or functions = { "TestMain" }, or remove it)");
        }
        out.given.push_back(std::move(rule));
    }
    return out;
}

} // namespace

Rules compile_rules(const Table& root, std::string_view source) {
    Rules rules;
    rules.extraction = extraction(root, source);
    rules.imports = imports(root, source);
    rules.autoload = autoload(root);
    rules.associations = associations(root, source);
    rules.receivers = receivers(root, source);
    rules.reopened = reopened(root, source);
    if (const Table* t = table_at(root, "entrypoints")) {
        rules.entrypoints = entrypoints(*t);
    }
    if (const Table* t = table_at(root, "tests")) {
        rules.tests = tests(*t, source);
    }
    rules.completion = completion(root);
    if (const Table* t = table_at(root, "types")) {
        rules.types = types(*t, source);
    }
    return rules;
}

} // namespace ulsp::plugin
