// The bridge from a loaded plugin (engine/plugin) to what extraction reads: a
// plugin's queries and `extraction` table become one ExtractionRules. The
// plugin is the single source of a language's extraction data; nothing in
// analysis holds per-language rules of its own.
#ifndef ULSP_ANALYSIS_EXTRACT_RULES_FROM_PLUGIN_HPP
#define ULSP_ANALYSIS_EXTRACT_RULES_FROM_PLUGIN_HPP

#include "analysis/extract/rules.hpp"
#include "engine/plugin/manifest.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

/// An official file's text is not copied: the result points into this binary.
QueryText query_text(const std::string& text);

/// `queries.tags/facts/locals/injections` and the `extraction` table of
/// `plugin`, mapped one to one. Pure: no query is compiled here
/// (parse::Language does that on first use, naming the plugin's query).
ExtractionRules rules_from_plugin(const plugin::Plugin& plugin);

/// Appends `part` behind its length, so no two lists of parts read alike.
void append_framed(std::string& out, std::string_view part);

/// Every rule that is no query, as text; `types` is types::fingerprint of the language's
/// type rules, "" when it has none. Folded into the extractor version
/// (parse/extractor_version.hpp): a rule change invalidates cached facts.
std::string rules_fingerprint(const ExtractionRules& rules, std::string_view types);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_RULES_FROM_PLUGIN_HPP
