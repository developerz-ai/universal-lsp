// The rules a language plugin declares: extraction queries plus the settings
// that shape FileFacts. Separated from LanguageSpec so detection and tier
// metadata are available without compiling rules (lazy loading: the extractor
// version is only known after rules compile).
#ifndef ULSP_ANALYSIS_PARSE_LANGUAGE_RULES_HPP
#define ULSP_ANALYSIS_PARSE_LANGUAGE_RULES_HPP

#include "analysis/extract/rules.hpp"
#include "analysis/parse/language_registry.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {

/// The plugin's extraction rules together with the extractor version hash.
/// The version is 0 until rules are loaded on first use by Language::load_rules().
struct LanguageRules {
    extract::ExtractionRules rules;
    /// Hash of everything that shapes this language's FileFacts:
    /// engine version, extractor revision, grammar ABI + metadata, tags query
    /// and rules. Zero when rules have not been loaded yet.
    std::uint64_t extractor_version = 0;

    /// Whether the rules have been populated from the plugin.
    bool loaded() const noexcept { return extractor_version != 0; }
};

/// Builds the rules and extractor version for a metadata-only LanguageSpec.
/// `spec` is the metadata-only spec (its extractor_version is 0); the rules are
/// read from the plugin that produced it via `PluginSpec`, once, on first use.
LanguageRules load_rules(const LanguageSpec& spec);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LANGUAGE_RULES_HPP