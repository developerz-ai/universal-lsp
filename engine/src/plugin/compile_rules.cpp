#include "engine/plugin/compile_rules.hpp"

#include "plugin/compile_parts.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <map>
#include <span>
#include <system_error>

namespace ulsp::plugin {
namespace {

/// Index of `name` in `names`; the schema already refused anything else.
template <class Enum, std::size_t N>
Enum enum_of(const std::array<std::string_view, N>& names, const std::string& name) {
    const auto it = std::find(names.begin(), names.end(), name);
    return static_cast<Enum>(it - names.begin());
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
    if (const std::string* suffix = string_at(*table, "attribute_suffix")) {
        out.attribute_suffix = *suffix;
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
    out.annotations = strings_at(*table, "annotations");
    out.provider_files = strings_at(*table, "provider_files");
    for (std::size_t i = 0; i < out.provider_files.size(); ++i) {
        const std::string& name = out.provider_files[i];
        if (name.empty() || name.find_first_of("/*") != std::string::npos) {
            fail_at(source, item_key("extraction.provider_files", i),
                    "is \"" + name + "\", not the name of a file",
                    R"(write the name alone, e.g. "conftest.py": one in any directory is meant)");
        }
    }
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

std::vector<Contract> contracts(const Table& receivers, std::string_view source) {
    std::vector<Contract> out;
    for (const Table* t : tables_at(receivers, "contracts")) {
        out.push_back({.of = *string_at(*t, "of"), .members = strings_at(*t, "members")});
        if (out.back().members.empty()) {
            fail_at(source, item_key("receivers.contracts", out.size() - 1) + ".members",
                    "is empty: every type has all of none",
                    R"(name them, e.g. { "Less" }, or remove the contract)");
        }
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
    out.contracts = contracts(*table, source);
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
    if (const std::string* n = string_at(*table, "foreign_names")) {
        out.foreign_names = index_of(foreign_names_names, *n);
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

/// `app/*`, compared name by name with a path of the index: `app/`, `./app`, `/app` and `app/**`
/// would be none.
bool path_below(std::string_view path) {
    for (;;) {
        const auto end = std::min(path.find('/'), path.size());
        const auto name = path.substr(0, end);
        if (name.empty() || name == "." || name == ".." || name == "**") {
            return false;
        }
        if (end == path.size()) {
            return true;
        }
        path.remove_prefix(end + 1);
    }
}

AutoloadRules autoload(const Table& root, std::string_view source) {
    const Table* table = table_at(root, "autoload");
    if (table == nullptr) {
        return {};
    }
    const auto check = [&](const std::string& path, const std::string& key) {
        if (!path_below(path)) {
            fail_at(source, key, "is \"" + path + "\", not a path below another",
                    R"(write its names with one `/` between them, e.g. "app/*")");
        }
    };
    check(*string_at(*table, "application"), "autoload.application");
    for (const std::string key : {"parts", "roots", "load_path"}) {
        const auto paths = strings_at(*table, key);
        for (std::size_t i = 0; i < paths.size(); ++i) {
            if (key != "load_path" || !paths[i].empty()) { // `""`: the workspace
                check(paths[i], item_key("autoload." + key, i));
            }
        }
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

std::vector<RunRule> runs(const Table& root, std::string_view source) {
    std::vector<RunRule> out;
    std::map<std::string, std::string> taken; // a word, and the method it runs
    const auto tables = tables_at(root, "runs");
    for (std::size_t i = 0; i < tables.size(); ++i) {
        const Table& table = *tables[i];
        const auto key = item_key("runs", i);
        const Tree* common = table.find("common");
        RunRule rule{.method = *string_at(table, "method"),
                     .calls = strings_at(table, "calls"),
                     .through = strings_at(table, "through"),
                     .given = strings_at(table, "given"),
                     .common = common != nullptr && std::get<bool>(common->value)};
        if (rule.calls.empty() && rule.given.empty()) {
            fail_at(source, key, "says no call that runs \"" + rule.method + "\"",
                    R"(add calls = { "perform_later" } or given = { "perform_all_later" })");
        }
        for (const auto* words : {&rule.calls, &rule.given}) {
            for (const auto& word : *words) {
                const auto [at, added] = taken.try_emplace(word, rule.method);
                if (word == rule.method || (!added && at->second != rule.method)) {
                    fail_at(source, key,
                            "has \"" + word + "\", which already runs \"" +
                                (word == rule.method ? word : at->second) + "\"",
                            "let each call run one method, of another name");
                }
            }
        }
        out.push_back(std::move(rule));
    }
    return out;
}

ActionRules actions(const Table& root) {
    const Table* table = table_at(root, "actions");
    return table == nullptr ? ActionRules{}
                            : ActionRules{.bases = strings_at(*table, "bases"),
                                          .through = strings_at(*table, "through")};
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
    rules.autoload = autoload(root, source);
    rules.associations = associations(root, source);
    rules.runs = runs(root, source);
    rules.actions = actions(root);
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
