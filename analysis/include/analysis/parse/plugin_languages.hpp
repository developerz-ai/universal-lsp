// A loaded plugin (engine/plugin) as the languages a LanguageRegistry holds:
// the one seam where a plugin's manifest, rules, type tables and callbacks
// become parse::LanguageSpec — for an official plugin loaded on first use and
// for the plugins a workspace's ulsp.lock installs alike.
#ifndef ULSP_ANALYSIS_PARSE_PLUGIN_LANGUAGES_HPP
#define ULSP_ANALYSIS_PARSE_PLUGIN_LANGUAGES_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/plugin/registry.hpp"

#include <memory>
#include <vector>

namespace ulsp::analysis::parse {

/// `language`, one of `plugin`'s manifest languages, with the plugin's rules,
/// type rules (indexed against the grammar here) and completion. `callbacks`:
/// where its Lua functions run, empty for a plugin that has none. Throws
/// PluginError for a grammar this binary cannot open.
LanguageSpec language_spec(const plugin::Plugin& plugin, const plugin::LanguageSpec& language,
                           PluginCallbacks callbacks);

/// Compiles the queries of every language of `plugin`, as its first file would. Throws
/// ConfigError for a pattern its grammar does not have and for a capture that means
/// nothing, such as a definition of no known kind (docs/plugins/kinds.md).
void check_queries(const plugin::Plugin& plugin);

/// `base` (the official languages) and every language of `installed`, one
/// registry. The plugins' callbacks run through one plugin::Registry over
/// `installed`, within `budget`; each plugin.lua is part of its languages'
/// extractor versions (LanguageSpec::identity). Throws ConfigError when an installed language
/// claims an id, name, extension or file name another language has.
std::shared_ptr<const LanguageRegistry> with_plugins(const LanguageRegistry& base,
                                                     std::vector<plugin::Plugin> installed,
                                                     const plugin::Budget& budget);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PLUGIN_LANGUAGES_HPP
