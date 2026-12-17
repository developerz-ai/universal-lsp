#include "analysis/extract/rules_from_plugin.hpp"

#include "engine/plugin/official.hpp"

#include <cstdint>

namespace ulsp::analysis::extract {
namespace {

// plugin::*_names list the values in the order of the analysis enums (after
// their `unspecified`/`none`), so an index maps by arithmetic.
static_assert(plugin::modifier_names.size() == modifier::count);
static_assert(plugin::visibility_names.size() == static_cast<std::size_t>(Visibility::internal));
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
// The receiver masks map by bit position: pin the spellings to the bits read below.
static_assert(plugin::member_access_names[0] == "arrow" &&
              plugin::member_access_names[1] == "colon");
static_assert(plugin::construction_names[0] == "type_call" &&
              plugin::construction_names[1] == "literal" &&
              plugin::construction_names[2] == "any_case_literal" &&
              plugin::construction_names[3] == "new_method");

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
    r.setter_suffix = table.setter_suffix;
    for (const auto& k : table.keywords) {
        r.keywords.push_back(
            {.token = k.token,
             .visibility = k.visibility ? visibility(*k.visibility) : Visibility::unspecified,
             .modifiers = k.modifiers});
    }
    r.wrappers = table.wrappers;
    if (table.name_visibility) {
        r.name_visibility = static_cast<NameVisibility>(*table.name_visibility + 1);
    }
    const auto& rt = plugin.rules.receivers;
    const auto has = [](std::uint8_t mask, std::size_t bit) { return (mask & (1U << bit)) != 0; };
    r.receivers = {.arrow = has(rt.member_access, 0),
                   .colon = has(rt.member_access, 1),
                   .type_call = has(rt.constructions, 0),
                   .literal = has(rt.constructions, 1),
                   .any_case_literal = has(rt.constructions, 2),
                   .new_method = has(rt.constructions, 3),
                   .declarations = rt.declarations
                                       ? static_cast<DeclarationOrder>(*rt.declarations + 1)
                                       : DeclarationOrder::none,
                   .implicit_self = rt.implicit_self,
                   .directory_package = rt.directory_package,
                   .members_only = rt.members_only,
                   .unseen_names = static_cast<UnseenNames>(rt.unseen_names.value_or(0)),
                   .agreeing_writes = plugin.rules.types && plugin.rules.types->agreeing_writes};
    return r;
}

void append_framed(std::string& out, std::string_view part) {
    out += std::to_string(part.size());
    out += ':';
    out += part;
}

std::string rules_fingerprint(const ExtractionRules& rules, std::string_view types) {
    // The bindings name every field: one added to the rules stops this compiling until
    // it is said where it goes.
    const auto& [tags, facts, locals, injections, qualifier, setter_suffix, keywords, wrappers,
                 name_visibility, receivers, match_limit] = rules;
    static_cast<void>(tags); // the queries are hashed as texts (parse::extractor_version)
    static_cast<void>(facts);
    static_cast<void>(locals);
    static_cast<void>(injections);
    const auto& [arrow, colon, type_call, literal, any_case_literal, new_method, declarations,
                 implicit_self, directory_package, members_only, unseen_names, agreeing_writes] =
        receivers;
    std::string out;
    append_framed(out, qualifier);
    append_framed(out, setter_suffix);
    for (const auto& k : keywords) {
        append_framed(out, k.token + "/" + std::to_string(static_cast<int>(k.visibility)) + "/" +
                               std::to_string(k.modifiers));
    }
    for (const auto& w : wrappers) {
        append_framed(out, w);
    }
    append_framed(out, std::to_string(static_cast<int>(name_visibility)));
    append_framed(out, std::to_string(match_limit));
    append_framed(out, std::string{"receivers/"} + (arrow ? "a" : "") + (colon ? "c" : "") +
                           (type_call ? "t" : "") + (literal ? "l" : "") +
                           (any_case_literal ? "L" : "") + (new_method ? "n" : "") + "/" +
                           std::to_string(static_cast<int>(declarations)) +
                           (implicit_self ? "/s" : "/") + (directory_package ? "d" : "") +
                           (members_only ? "m" : "") + (agreeing_writes ? "w" : "") + "/" +
                           std::to_string(static_cast<int>(unseen_names)));
    if (!types.empty()) {
        append_framed(out, types);
    }
    return out;
}

} // namespace ulsp::analysis::extract
