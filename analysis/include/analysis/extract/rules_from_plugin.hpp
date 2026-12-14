// The bridge from a loaded plugin (engine/plugin) to what extraction reads: a
// plugin's queries and `extraction` table become one ExtractionRules. The
// plugin is the single source of a language's extraction data; nothing in
// analysis holds per-language rules of its own.
#ifndef ULSP_ANALYSIS_EXTRACT_RULES_FROM_PLUGIN_HPP
#define ULSP_ANALYSIS_EXTRACT_RULES_FROM_PLUGIN_HPP

#include "analysis/extract/rules.hpp"
#include "engine/plugin/manifest.hpp"

namespace ulsp::analysis::extract {

/// An official file's text is not copied: the result points into this binary.
QueryText query_text(const std::string& text);

/// `queries.tags/facts/locals/injections` and the `extraction` table of
/// `plugin`, mapped one to one. Pure: no query is compiled here
/// (parse::Language does that on first use, naming the plugin's query).
ExtractionRules rules_from_plugin(const plugin::Plugin& plugin);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_RULES_FROM_PLUGIN_HPP
