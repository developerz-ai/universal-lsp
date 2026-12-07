// Languages the engine can parse: grammar + extraction rules + compiled queries,
// and the detection that maps a file to one. A grammar's official plugin
// (plugins/<dir>/) supplies its rules, import resolution and detection; a
// grammar without one (json, bash) has a detection row and its own tags.scm.
//
// Detection order, first hit wins: config override (by extension or file
// name) → extension / exact file name → shebang interpreter → editor modeline
// (vim `ft=` / `filetype=`, emacs `-*- mode: x -*-`) in the first five lines.
// The override goes first because it is the user saying "this registry's
// guess is wrong here".
//
// Queries compile on first use of a language, once, and are shared read-only
// across threads afterwards. A query that does not compile is a ConfigError
// naming the language and the query — thrown, not logged.
#ifndef ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_HPP
#define ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_HPP

#include "analysis/extract/rules.hpp"
#include "analysis/grammars.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/plugin/compile_rules.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::parse {

struct LanguageSpec {
    const Grammar* grammar = nullptr;
    extract::ExtractionRules rules;
    /// Lower-case, with the dot: ".ts".
    std::vector<std::string> extensions;
    /// Exact base names: "Rakefile".
    std::vector<std::string> file_names;
    /// Shebang program names: "python3", "node".
    std::vector<std::string> interpreters;
    /// Other names (modelines, injection info strings): "py", "js".
    std::vector<std::string> aliases;
    /// The plugin's `imports` table; resolution reads its resolvers.
    plugin::ImportRules imports;
};

class Language {
public:
    explicit Language(LanguageSpec spec);

    std::string_view id() const noexcept { return spec_.grammar->id; }

    const Grammar& grammar() const noexcept { return *spec_.grammar; }

    const TSLanguage* ts_language() const noexcept { return spec_.grammar->language; }

    const extract::ExtractionRules& rules() const noexcept { return spec_.rules; }

    const LanguageSpec& spec() const noexcept { return spec_; }

    const CompiledQuery& tags() const;

    const CompiledQuery* facts() const { return opt(compiled().facts); }

    /// The locals query when tags or facts use `#is? local`; nullptr otherwise,
    /// so a language pays for scope analysis only when a predicate reads it.
    const CompiledQuery* locals() const {
        const auto& c = compiled();
        return c.locals_used ? opt(c.locals) : nullptr;
    }

    const CompiledQuery* injections() const { return opt(compiled().injections); }

    /// Hash of everything that shapes this language's FileFacts: engine version,
    /// extractor revision, grammar ABI + metadata, tags query and rules.
    std::uint64_t extractor_version() const noexcept { return extractor_version_; }

private:
    struct Compiled {
        std::optional<CompiledQuery> tags;
        std::optional<CompiledQuery> facts;
        std::optional<CompiledQuery> locals;
        std::optional<CompiledQuery> injections;
        bool locals_used = false;
    };

    static const CompiledQuery* opt(const std::optional<CompiledQuery>& q) {
        return q ? &*q : nullptr;
    }

    const Compiled& compiled() const;

    LanguageSpec spec_;
    std::uint64_t extractor_version_ = 0;
    mutable std::once_flag once_;
    mutable Compiled compiled_;
};

/// Config overrides: ".ext" or exact base name -> language id.
using DetectOverrides = std::unordered_map<std::string, std::string>;

class LanguageRegistry {
public:
    /// Throws ConfigError for a duplicate id, or an extension / file name /
    /// interpreter / alias claimed by two languages.
    explicit LanguageRegistry(std::vector<LanguageSpec> specs);

    /// Every compiled-in grammar with its official plugin's rules and detection.
    /// Throws PluginError when an official plugin does not load.
    static const LanguageRegistry& builtin();

    const Language* find(std::string_view id) const noexcept;

    /// By id or alias, case-insensitively ("Python", "py", "c++").
    const Language* find_by_name(std::string_view name) const;

    /// `path` is used for its extension and base name only; `head` is the
    /// start of the file (shebang, modeline). nullptr: no language claims it.
    /// Throws ConfigError when an override names a language not registered.
    const Language* detect(std::string_view path, std::string_view head,
                           const DetectOverrides& overrides = {}) const;

    std::span<const std::unique_ptr<Language>> languages() const noexcept { return languages_; }

private:
    std::vector<std::unique_ptr<Language>> languages_;
    std::unordered_map<std::string, const Language*> by_extension_;
    std::unordered_map<std::string, const Language*> by_file_name_;
    std::unordered_map<std::string, const Language*> by_interpreter_;
    std::unordered_map<std::string, const Language*> by_name_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_HPP
