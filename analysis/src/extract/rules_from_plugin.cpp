#include "analysis/extract/rules_from_plugin.hpp"

#include "engine/plugin/official.hpp"

#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>

namespace ulsp::analysis::extract {
namespace {

// plugin::*_names list the values in the order of the analysis enums (after
// their `unspecified`/`none`), so an index maps by arithmetic.
static_assert(plugin::modifier_names.size() == modifier::count);
static_assert(plugin::visibility_names.size() == static_cast<std::size_t>(Visibility::package));
static_assert(plugin::name_visibility_names.size() ==
              static_cast<std::size_t>(NameVisibility::underscore_is_private));
static_assert(plugin::declaration_order_names.size() ==
              static_cast<std::size_t>(DeclarationOrder::name_type));
static_assert(plugin::unseen_names_names.size() ==
              static_cast<std::size_t>(UnseenNames::namespace_) + 1);
static_assert(plugin::unseen_names_names[0] == "candidates" &&
              plugin::unseen_names_names[2] == "linker" &&
              plugin::unseen_names_names[4] == "es_module" &&
              plugin::unseen_names_names[6] == "namespace");
static_assert(plugin::foreign_names_names.size() == static_cast<std::size_t>(ForeignNames::global));
// The receiver masks map by bit position: pin the spellings to the bits read below.
static_assert(plugin::member_access_names[0] == "arrow" &&
              plugin::member_access_names[1] == "colon");
static_assert(plugin::construction_names[0] == "type_call" &&
              plugin::construction_names[1] == "literal" &&
              plugin::construction_names[2] == "any_case_literal" &&
              plugin::construction_names[3] == "new_method");
static_assert(plugin::apart_by_names[0] == "method" && plugin::apart_by_names[1] == "base");

Visibility visibility(std::uint8_t index) {
    return static_cast<Visibility>(index + 1);
}

} // namespace

QueryText query_text(const std::string& text) {
    const auto compiled_in = plugin::official_text(text);
    return compiled_in.empty() ? QueryText(text) : QueryText::compiled_in(compiled_in);
}

ExtractionRules rules_from_plugin(const plugin::Plugin& plugin) {
    const auto& q = plugin.manifest;
    const auto& table = plugin.rules.extraction;
    ExtractionRules r;
    r.tags_query = query_text(q.query(plugin::QueryKind::tags));
    r.facts_query = query_text(q.query(plugin::QueryKind::facts));
    r.locals_query = query_text(q.query(plugin::QueryKind::locals));
    r.injections_query = query_text(q.query(plugin::QueryKind::injections));
    r.qualifier = table.qualifier;
    r.module_qualifier = table.module_qualifier;
    r.setter_suffix = table.setter_suffix;
    r.attribute_suffix = table.attribute_suffix;
    for (const auto& k : table.keywords) {
        r.keywords.push_back(
            {.token = k.token,
             .visibility = k.visibility ? visibility(*k.visibility) : Visibility::unspecified,
             .modifiers = k.modifiers});
    }
    r.wrappers = table.wrappers;
    r.annotations = table.annotations;
    r.provider_files = table.provider_files;
    if (table.name_visibility) {
        r.name_visibility = static_cast<NameVisibility>(*table.name_visibility + 1);
    }
    const auto& rt = plugin.rules.receivers;
    const auto has = [](std::uint8_t mask, std::size_t bit) { return (mask & (1U << bit)) != 0; };
    r.receivers = {
        .arrow = has(rt.member_access, 0),
        .colon = has(rt.member_access, 1),
        .type_call = has(rt.constructions, 0),
        .literal = has(rt.constructions, 1),
        .any_case_literal = has(rt.constructions, 2),
        .new_method = has(rt.constructions, 3),
        .constructors = rt.constructors,
        .contracts = rt.contracts,
        .instance_separator = rt.instance_separator,
        .declarations = rt.declarations ? static_cast<DeclarationOrder>(*rt.declarations + 1)
                                        : DeclarationOrder::none,
        .implicit_self = rt.implicit_self,
        .directory_package = rt.directory_package,
        .members_only = rt.members_only,
        .callable_fields = rt.callable_fields,
        .unseen_names = static_cast<UnseenNames>(rt.unseen_names.value_or(0)),
        .foreign_names = rt.foreign_names ? static_cast<ForeignNames>(*rt.foreign_names + 1)
                                          : ForeignNames::none,
        .globals = rt.globals,
        .agreeing_writes = plugin.rules.types && plugin.rules.types->agreeing_writes,
        .family = rt.family,
        .elsewhere = rt.elsewhere};
    r.singular = plugin.rules.associations.singular;
    r.runs = plugin.rules.runs;
    const auto& opened = plugin.rules.reopened;
    r.reopened.kinds = opened.kinds;
    r.reopened.apart_by_method = has(opened.apart_by, 0);
    r.reopened.apart_by_base = has(opened.apart_by, 1);
    r.reopened.package_files = opened.package_files;
    r.reopened.nested_packages = opened.nested_packages;
    return r;
}

void append_framed(std::string& out, std::string_view part) {
    out += std::to_string(part.size());
    out += ':';
    out += part;
}

namespace {

/// Every field goes in behind its length and every list behind its count, so no two
/// rule sets read alike however their entries are spelled: there is no way to add a
/// list's entries without its count first.
class Fingerprint {
public:
    void add(std::string_view part) { append_framed(out_, part); }

    void add(bool flag) { add(std::string_view(flag ? "1" : "0")); }

    template <class T>
        requires std::is_integral_v<T> || std::is_enum_v<T>
    void add(T value) {
        if constexpr (std::is_enum_v<T>) {
            add(static_cast<std::int64_t>(value));
        } else {
            add(std::string_view(std::to_string(value)));
        }
    }

    template <class List, class Each>
    void list(const List& items, const Each& each) {
        add(items.size());
        for (const auto& item : items) {
            each(item);
        }
    }

    std::string take() && { return std::move(out_); }

private:
    std::string out_;
};

} // namespace

std::string rules_fingerprint(const ExtractionRules& rules, std::string_view types) {
    // The bindings name every field: one added to the rules stops this compiling until
    // it is said where it goes.
    const auto& [tags, facts, locals, injections, qualifier, module_qualifier, setter_suffix,
                 attribute_suffix, keywords, wrappers, annotations, provider_files, name_visibility,
                 receivers, singular, runs, reopened, match_limit] = rules;
    static_cast<void>(provider_files); // no fact of a file depends on them
    static_cast<void>(attribute_suffix);
    static_cast<void>(tags); // the queries are hashed as texts (parse::extractor_version)
    static_cast<void>(facts);
    static_cast<void>(locals);
    static_cast<void>(injections);
    static_cast<void>(reopened); // no fact of a file depends on it
    const auto& [arrow, colon, type_call, literal, any_case_literal, new_method, constructors,
                 contracts, instance_separator, declarations, implicit_self, directory_package,
                 members_only, callable_fields, unseen_names, foreign_names, globals,
                 agreeing_writes, family, elsewhere] = receivers;
    static_cast<void>(constructors); // no fact of a file depends on them
    static_cast<void>(contracts);
    static_cast<void>(family);
    static_cast<void>(elsewhere);
    static_cast<void>(instance_separator);
    static_cast<void>(foreign_names);
    Fingerprint out;
    out.add(qualifier);
    out.add(module_qualifier);
    out.add(setter_suffix);
    out.list(keywords, [&out](const KeywordRule& k) {
        const auto& [token, visibility, modifiers] = k;
        out.add(token);
        out.add(visibility);
        out.add(modifiers);
    });
    out.list(wrappers, [&out](const std::string& w) { out.add(w); });
    out.add(name_visibility);
    out.add(match_limit);
    for (const bool flag :
         {arrow, colon, type_call, literal, any_case_literal, new_method, implicit_self,
          directory_package, members_only, callable_fields, agreeing_writes}) {
        out.add(flag);
    }
    out.add(declarations);
    out.add(unseen_names);
    out.list(globals, [&out](const std::string& name) { out.add(name); });
    out.add(types);          // "" when the language has no type rules
    if (!singular.empty()) { // a language without any hashes what it did before there were
        out.list(singular, [&out](const plugin::SingularEnding& ending) {
            out.add(ending.many);
            out.add(ending.one);
        });
    }
    if (!annotations.empty()) { // the same
        out.list(annotations, [&out](const std::string& type) { out.add(type); });
    }
    if (!runs.empty()) {
        out.add(std::string_view("runs")); // neither of the two before it
        out.list(runs, [&out](const plugin::RunRule& rule) {
            const auto& [method, calls, through, given, common] = rule;
            out.add(method);
            for (const auto* words : {&calls, &through, &given}) {
                out.list(*words, [&out](const std::string& word) { out.add(word); });
            }
            out.add(common);
        });
    }
    return std::move(out).take();
}

} // namespace ulsp::analysis::extract
