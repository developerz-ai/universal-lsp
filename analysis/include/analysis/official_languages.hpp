// The languages the official plugins serve: one row each, read from the plugins
// when the binary was built, and the plugin itself, loaded when its language is
// first used.
//
// A row holds all that naming a file's language, compiling its queries and
// versioning its facts take, so none of that runs a plugin's Lua. The table is
// made by analysis/src/grammars/language_table_main.cpp, which loads every
// plugin to write it: a plugin that does not load fails the build.
// plugins_language_table_test holds the rows against the plugins.
#ifndef ULSP_ANALYSIS_OFFICIAL_LANGUAGES_HPP
#define ULSP_ANALYSIS_OFFICIAL_LANGUAGES_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/types/rule_index.hpp"

#include <optional>
#include <span>
#include <string_view>

namespace ulsp::analysis {

struct OfficialRow {
    /// The language's id, which is its grammar's.
    std::string_view id;
    /// plugins/<dir>.
    std::string_view dir;
    /// As LanguageSpec names them.
    std::span<const std::string_view> extensions;
    std::span<const std::string_view> shared_extensions;
    std::span<const std::string_view> content_markers;
    std::span<const std::string_view> file_names;
    std::span<const std::string_view> interpreters;
    std::span<const std::string_view> aliases;
    /// Query files, relative to the plugin dir; empty: the plugin has none.
    std::string_view tags;
    std::string_view facts;
    std::string_view locals;
    std::string_view injections;
    std::string_view highlights;
    /// The plugin has a `types` table: the language is Tier 3.
    bool types;
    /// extract::rules_fingerprint of the plugin's rules.
    std::string_view rules;
};

/// Every official language, by plugin directory name.
std::span<const OfficialRow> official_rows() noexcept;

/// nullptr: no official plugin serves `id`.
const OfficialRow* find_official_row(std::string_view id) noexcept;

/// An official plugin as its language's users read it. `spec.id` equals
/// `row.id`, which is the grammar's id: an official language keeps the id and
/// the extractor-version bytes it has always had. A community language instead
/// gets its id from the plugin, and may differ from its grammar's id.
struct OfficialLanguage {
    parse::LanguageSpec spec;
    /// The plugin's type rules, indexed against the grammar: one per load.
    std::optional<types::RuleIndex> types;
    plugin::CompletionRules completion;
};

/// The language of `row`, one of official_rows(). The first call loads its plugin; every
/// later one, on any thread, gets the same object, which lives as long as the process.
/// Throws PluginError when the plugin does not load; the next call tries again.
const OfficialLanguage& official_language(const OfficialRow& row);

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_OFFICIAL_LANGUAGES_HPP
