// Languages the engine can parse: grammar + extraction rules + compiled queries,
// and the detection that maps a file to one. A grammar's official plugin
// (plugins/<dir>/) supplies its rules, import resolution and detection; every
// grammar has one.
//
// Detection order, first hit wins: config override (by extension or file
// name) → extension / exact file name → shebang interpreter → editor modeline
// (vim `ft=` / `filetype=`, emacs `-*- mode: x -*-`) in the first five lines.
// The override goes first because it is the user saying "this registry's
// guess is wrong here".
//
// Queries compile on first use of a language and are shared read-only across
// threads afterwards, through a handle (Queries) that keeps them alive. A
// process with nothing to parse drops them (drop_queries: a daemon at rest);
// the next use compiles them again. A query that does not compile is a
// ConfigError naming the language and the query — thrown, not logged.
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
#include <utility>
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
    /// The plugin's `entrypoints` table: where execution starts, so code only
    /// they reach is not reported as unreferenced.
    plugin::EntrypointRules entrypoints;
};

/// One language's compiled queries, alive as long as a handle to them is.
class Queries {
public:
    const CompiledQuery& tags() const { return compiled_->tags; }

    const CompiledQuery* facts() const { return opt(compiled_->facts); }

    /// The locals query when tags or facts use `#is? local`; nullptr otherwise,
    /// so a language pays for scope analysis only when a predicate reads it.
    const CompiledQuery* locals() const { return compiled_->locals_used ? scope_query() : nullptr; }

    const CompiledQuery* scope_query() const { return opt(compiled_->locals); }

    const CompiledQuery* injections() const { return opt(compiled_->injections); }

private:
    friend class Language;

    struct Compiled {
        explicit Compiled(CompiledQuery t) : tags(std::move(t)) {}

        CompiledQuery tags;
        std::optional<CompiledQuery> facts;
        std::optional<CompiledQuery> locals;
        std::optional<CompiledQuery> injections;
        bool locals_used = false;
    };

    explicit Queries(std::shared_ptr<const Compiled> compiled) : compiled_(std::move(compiled)) {}

    static const CompiledQuery* opt(const std::optional<CompiledQuery>& q) {
        return q ? &*q : nullptr;
    }

    std::shared_ptr<const Compiled> compiled_;
};

class Language {
public:
    explicit Language(LanguageSpec spec);

    std::string_view id() const noexcept { return spec_.grammar->id; }

    const Grammar& grammar() const noexcept { return *spec_.grammar; }

    const TSLanguage* ts_language() const noexcept { return spec_.grammar->language; }

    const extract::ExtractionRules& rules() const noexcept { return spec_.rules; }

    const LanguageSpec& spec() const noexcept { return spec_; }

    /// The compiled queries, compiled now if they are not (first use, or
    /// after drop_queries). Thread-safe.
    Queries queries() const;

    /// Releases this language's compiled queries; handles already taken keep
    /// theirs. Thread-safe.
    void drop_queries() const noexcept;

    bool queries_compiled() const noexcept;

    /// Hash of everything that shapes this language's FileFacts: engine version,
    /// extractor revision, grammar ABI + metadata, tags query and rules.
    std::uint64_t extractor_version() const noexcept { return extractor_version_; }

private:
    LanguageSpec spec_;
    std::uint64_t extractor_version_ = 0;
    mutable std::mutex mutex_;
    mutable std::shared_ptr<const Queries::Compiled> compiled_;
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

    /// Language::drop_queries for every language: a process with nothing to
    /// parse hands their heap back.
    void drop_queries() const noexcept;

private:
    std::vector<std::unique_ptr<Language>> languages_;
    std::unordered_map<std::string, const Language*> by_extension_;
    std::unordered_map<std::string, const Language*> by_file_name_;
    std::unordered_map<std::string, const Language*> by_interpreter_;
    std::unordered_map<std::string, const Language*> by_name_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_HPP
