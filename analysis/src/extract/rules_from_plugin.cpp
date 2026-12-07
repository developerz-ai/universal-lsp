#include "analysis/extract/rules_from_plugin.hpp"

#include <cstdint>

namespace ulsp::analysis::extract {
namespace {

// plugin::*_names list the values in the order of the analysis enums (after
// their `unspecified`/`none`), so an index maps by arithmetic.
static_assert(plugin::modifier_names.size() == modifier::count);
static_assert(plugin::visibility_names.size() == static_cast<std::size_t>(Visibility::internal));
static_assert(plugin::name_visibility_names.size() ==
              static_cast<std::size_t>(NameVisibility::underscore_is_private));

Visibility visibility(std::uint8_t index) {
    return static_cast<Visibility>(index + 1);
}

} // namespace

ExtractionRules rules_from_plugin(const plugin::Plugin& plugin) {
    const auto& q = plugin.manifest;
    const auto& table = plugin.rules.extraction;
    ExtractionRules r;
    r.tags_query = q.query(plugin::QueryKind::tags);
    r.facts_query = q.query(plugin::QueryKind::facts);
    r.locals_query = q.query(plugin::QueryKind::locals);
    r.injections_query = q.query(plugin::QueryKind::injections);
    r.qualifier = table.qualifier;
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
    return r;
}

} // namespace ulsp::analysis::extract
