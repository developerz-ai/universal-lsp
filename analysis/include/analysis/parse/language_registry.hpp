// Languages the engine can parse: grammar + extraction rules + compiled queries,
// and the detection that maps a file to one. A grammar's official plugin
// (plugins/<dir>/) supplies its rules, import resolution and detection; every
// grammar has one.
//
// Detection, the queries and the extractor version come from a table the build
// made (analysis/official_languages.hpp): they run no plugin. The rest of a
// built-in language — spec(), rules() — loads its plugin on first use.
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
#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/grammars.hpp"
#include "analysis/parse/extractor_version.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "engine/plugin/content_markers.hpp"
#include "engine/plugin/manifest.hpp"

#include <algorithm>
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

namespace ulsp::analysis {
struct OfficialRow;
struct OfficialLanguage;
const OfficialLanguage& official_language(const OfficialRow& row);
} // namespace ulsp::analysis

namespace ulsp::analysis::parse {

/// Loads the plugin behind a row; official_language outside tests.
using OfficialLoader = const OfficialLanguage& (*)(const OfficialRow&);

/// Detection and declared depth, available without compiling plugin rules.
/// Populated from a plugin manifest's `languages` table; the id is a plugin
/// language id, which need not equal a grammar id.
struct LanguageMetadata {
    std::string id;
    std::vector<std::string> extensions;
    std::vector<std::string> shared_extensions;
    std::vector<std::string> content_markers;
    std::vector<std::string> file_names;
    std::vector<std::string> interpreters;
    std::vector<std::string> aliases;
    /// The declared depth, e.g. "T2+T4" or "T1+tags" (ADR 0005). Empty when
    /// the plugin does not declare one; never guessed from rule contents.
    std::string tier;
    /// The extractor version hash when rules have been compiled; 0 when only
    /// metadata is available (rules not yet loaded).
    std::uint64_t extractor_version = 0;
};

/// A plugin's declaration, enough to build detection metadata before its rule
/// tables or queries are compiled. Manifest text is owned by the spec.
struct PluginSpec {
    plugin::Manifest manifest;
    std::string origin;
};

/// Tier declared by a plugin manifest's query text, before rules compile.
inline std::string manifest_tier(const plugin::Manifest& manifest) {
    return manifest.query(plugin::QueryKind::tags).empty() ? "syntax" : "structure";
}

/// The manifest part of a loaded plugin: no rule table or query is compiled.
inline PluginSpec plugin_spec(const plugin::Plugin& plugin) {
    return {.manifest = plugin.manifest, .origin = plugin.origin};
}

struct LanguageSpec {
    const Grammar* grammar = nullptr;
    extract::ExtractionRules rules;
    /// The plugin's highlights.scm (empty: no semantic tokens) and the plugin
    /// it comes from, "plugins/go". Colours shape no FileFacts: not hashed.
    extract::QueryText highlights;
    std::string origin;
    /// Lower-case, with the dot: ".ts".
    std::vector<std::string> extensions;
    /// Another language's extensions, and the constructs (ContentMarkers) that
    /// make a file with one of them this language's: C++ in a `.h`.
    std::vector<std::string> shared_extensions{};
    std::vector<std::string> content_markers{};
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
    /// Plugin language id when it differs from the grammar id (installed plugins
    /// may serve a dialect with its own id over a compiled-in grammar). Empty:
    /// the grammar id is the language id.
    std::string language_id;
    /// The plugin version whose rules this spec carries, for per-language provenance.
    std::uint64_t extractor_version = 0;
    /// Optional: the plugin spec for lazy rule loading. Populated for builtin
    /// languages so rules can be compiled on first use via Language::load_rules().
    std::optional<PluginSpec> plugin_spec;
};

/// Detection metadata from a rule-bearing spec, for the builtin registry.
inline LanguageMetadata metadata_of(const LanguageSpec& spec, std::string_view tier,
                                    std::uint64_t extractor_version = 0) {
    return {.id = std::string(spec.grammar->id),
            .extensions = spec.extensions,
            .shared_extensions = spec.shared_extensions,
            .content_markers = spec.content_markers,
            .file_names = spec.file_names,
            .interpreters = spec.interpreters,
            .aliases = spec.aliases,
            .tier = std::string(tier),
            .extractor_version = extractor_version};
}

/// Builds rules for an installed plugin language over a compiled-in grammar.
/// `language.id` stays distinct from `grammar->id` in the registry.
/// Lazy: metadata is available immediately; rules and queries compile on
/// first use via Language::queries().
inline LanguageSpec language_spec(const plugin::Plugin& plugin, const Grammar* grammar,
                                  const plugin::LanguageSpec& language) {
    return {.grammar = grammar,
            .rules = extract::rules_from_plugin(
                plugin), // Query texts populated; queries compile on first use
            .highlights = extract::query_text(plugin.manifest.query(plugin::QueryKind::highlights)),
            .origin = plugin.origin,
            .extensions = language.extensions,
            .shared_extensions = language.shared_extensions,
            .content_markers = language.content_markers,
            .file_names = language.filenames,
            .interpreters = language.shebangs,
            .aliases = language.aliases,
            .imports = plugin.rules.imports,
            .entrypoints = plugin.rules.entrypoints,
            .language_id = language.id,
            .extractor_version = 0, // 0 = not yet computed (computed in Language ctor from rules)
            .plugin_spec = PluginSpec{.manifest = plugin.manifest, .origin = plugin.origin}};
}

/// One language's compiled queries, alive as long as a handle to them is.
class Queries {
public:
    /// tags.scm, then the rules' facts query, as one query: what a run costs
    /// is mostly the walk over the tree, so the two share one. Without the
    /// patterns of rooted().
    const CompiledQuery& extraction() const { return compiled_->extraction; }

    /// Whether `pattern` of extraction() is the facts query's, not tags.scm's.
    bool from_rules(std::uint32_t pattern) const { return pattern >= compiled_->first_fact; }

    /// The patterns of tags.scm and the facts query that start at the tree's
    /// root node (parse/rooted_patterns.hpp), to run with max_start_depth 0;
    /// nullptr when the language has none.
    const CompiledQuery* rooted() const { return opt(compiled_->rooted); }

    bool rooted_from_rules(std::uint32_t pattern) const {
        return pattern >= compiled_->rooted_first_fact;
    }

    /// The pattern of extraction() that matches every node of the root's type
    /// and nothing else (kNoCapture without rooted()). A match that is not the
    /// tree's root says the type also occurs below it — an error recovery put
    /// it there — and rooted() must then run without a depth limit.
    std::uint32_t root_sentinel() const { return compiled_->root_sentinel; }

    /// The locals query when tags or facts use `#is? local`; nullptr otherwise,
    /// so a language pays for scope analysis only when a predicate reads it.
    const CompiledQuery* locals() const { return compiled_->locals_used ? scope_query() : nullptr; }

    const CompiledQuery* scope_query() const { return opt(compiled_->locals); }

    const CompiledQuery* injections() const { return opt(compiled_->injections); }

private:
    friend class Language;

    struct Compiled {
        explicit Compiled(CompiledQuery q) : extraction(std::move(q)) {}

        CompiledQuery extraction;
        std::uint32_t first_fact = 0;
        std::optional<CompiledQuery> rooted;
        std::uint32_t rooted_first_fact = 0;
        std::uint32_t root_sentinel = kNoCapture;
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

    /// The built-in language of an official plugin, not loaded yet. `row` is one of
    /// official_rows(): the language refers to it for as long as it lives.
    explicit Language(const OfficialRow& row, OfficialLoader load = official_language);

    /// A plugin language id may differ from the grammar it is served over.
    std::string_view id() const noexcept {
        if (spec_) {
            return spec_->language_id.empty() ? spec_->grammar->id : spec_->language_id;
        }
        return grammar_->id;
    }

    const Grammar& grammar() const noexcept { return *grammar_; }

    const TSLanguage* ts_language() const noexcept { return grammar_->language; }

    /// The query texts. Loads no plugin.
    const QuerySources& sources() const noexcept { return sources_; }

    /// What the language was declared with. A built-in language's plugin is loaded now if
    /// it was not: PluginError when it does not load. Thread-safe; the reference is valid
    /// as long as this language.
    const LanguageSpec& spec() const;

    const extract::ExtractionRules& rules() const { return spec().rules; }

    /// The compiled queries, compiled now if they are not (first use, or
    /// after drop_queries). Thread-safe.
    Queries queries() const;

    /// The plugin's highlights.scm, compiled on first use like queries(), but
    /// apart from them: indexing never needs it. nullptr: the plugin has none.
    /// Throws ConfigError naming the plugin and file. Thread-safe.
    std::shared_ptr<const CompiledQuery> highlights() const;

    /// Releases this language's compiled queries; handles already taken keep
    /// theirs. Thread-safe.
    void drop_queries() const noexcept;

    bool queries_compiled() const noexcept;

    /// Ensure rules are loaded into the spec (for lazy-loaded languages).
    /// Returns the spec with rules populated.
    LanguageSpec load_rules() const;

    /// Hash of everything that shapes this language's FileFacts: engine version,
    /// extractor revision, grammar ABI + metadata, tags query and rules.
    /// Available without loading a plugin.
    std::uint64_t extractor_version() const noexcept { return extractor_version_; }

private:
    /// tags.scm and the facts query as the queries a file is run through.
    static std::shared_ptr<Queries::Compiled> compile_extraction(const TSLanguage* lang,
                                                                 const std::string& tags,
                                                                 const std::string& facts,
                                                                 const std::string& id);

    /// A built-in language's row; nullptr when spec_ was given.
    const OfficialRow* row_ = nullptr;
    OfficialLoader load_ = nullptr;
    std::optional<LanguageSpec> spec_;
    const Grammar* grammar_;
    QuerySources sources_;
    /// The plugin, "plugins/go", to name in a query's errors.
    std::string origin_;
    mutable std::uint64_t extractor_version_ = 0;
    mutable std::mutex mutex_;
    mutable std::shared_ptr<const Queries::Compiled> compiled_;
    mutable std::shared_ptr<const CompiledQuery> highlights_;
};

/// Config overrides: ".ext" or exact base name -> language id.
using DetectOverrides = std::unordered_map<std::string, std::string>;

class LanguageRegistry {
public:
    /// Throws ConfigError for a duplicate id, or an extension / file name /
    /// interpreter / alias claimed by two languages.
    explicit LanguageRegistry(std::vector<LanguageSpec> specs);

    /// The official languages, each loaded by `load` on its first use.
    static LanguageRegistry official(OfficialLoader load);

    /// Every compiled-in grammar with its official plugin's rules and detection.
    /// Loads no plugin: metadata is available immediately; each Language loads
    /// its plugin and compiles rules on first use via Language::queries().
    static const LanguageRegistry& builtin();

    /// A per-workspace registry from plugin declarations (official plus any
    /// installed from a ulsp.lock). Detection and tier work before rules load;
    /// unknown plugin languages are kept for `metadata()` only and are never
    /// mistaken for compiled-in grammars.
    explicit LanguageRegistry(std::vector<PluginSpec> plugin_specs) {
        for (const auto& spec : plugin_specs) {
            const std::string tier = manifest_tier(spec.manifest);
            for (const auto& lang : spec.manifest.languages) {
                metadata_.push_back({
                    .id = lang.id,
                    .extensions = lang.extensions,
                    .shared_extensions = lang.shared_extensions,
                    .content_markers = lang.content_markers,
                    .file_names = lang.filenames,
                    .interpreters = lang.shebangs,
                    .aliases = lang.aliases,
                    .tier = tier,
                    .extractor_version = 0, // Rules not loaded yet
                });
            }
        }
    }

    /// Build full LanguageSpecs from plugin specs for languages that need to be
    /// compiled. Called when a language is first used (lazy loading).
    /// Returns a vector of LanguageSpecs ready for LanguageRegistry construction.
    static std::vector<LanguageSpec>
    build_from_plugins(const std::vector<PluginSpec>& plugin_specs);

    /// All detected languages and their declared tier, available before any
    /// rule or query has been compiled.
    std::span<const LanguageMetadata> metadata() const noexcept { return metadata_; }

    const LanguageMetadata* metadata(std::string_view id) const noexcept {
        const auto it = std::ranges::find_if(metadata_, [&](const auto& m) { return m.id == id; });
        return it == metadata_.end() ? nullptr : &*it;
    }

    /// The extractor hash of a held language (`Language::extractor_version()`).
    /// Zero for metadata-only languages that have not been compiled yet.
    std::uint64_t extractor_version(std::string_view id) const noexcept {
        const auto it =
            std::ranges::find_if(extractor_versions_, [&](const auto& v) { return v.first == id; });
        return it == extractor_versions_.end() ? 0 : it->second;
    }

    const Language* find(std::string_view id) const noexcept;

    /// By id or alias, case-insensitively ("Python", "py", "c++").
    const Language* find_by_name(std::string_view name) const;

    /// The one answer to "which language is this file?", for the index and the
    /// editor alike. `path` is used for its extension and base name only;
    /// `text` is the whole file, and may be empty when `reads_text(path)` is
    /// false. nullptr: no language claims it.
    /// Throws ConfigError when an override names a language not registered.
    const Language* detect(std::string_view path, std::string_view text,
                           const DetectOverrides& overrides = {}) const;

    /// The name alone does not settle `path`'s language: a shared extension
    /// (`.h`), or one nobody claims (shebang, modeline).
    bool reads_text(std::string_view path) const;

    std::span<const std::unique_ptr<Language>> languages() const noexcept { return languages_; }

    /// Language::drop_queries for every language: a process with nothing to
    /// parse hands their heap back.
    void drop_queries() const noexcept;

private:
    /// The built-in languages, in the order of analysis::grammars().
    LanguageRegistry();

    /// Enters `language` under every name `claims` (its LanguageSpec or OfficialRow) lists.
    template <class Claims>
    void add(std::unique_ptr<Language> language, const Claims& claims);

    /// The language a shared extension's file is in when its text says so.
    struct Claimant {
        const Language* language;
        plugin::ContentMarkers markers;
    };

    std::vector<std::unique_ptr<Language>> languages_;
    std::vector<LanguageMetadata> metadata_;
    std::vector<std::pair<std::string, std::uint64_t>> extractor_versions_;
    std::unordered_map<std::string, Claimant> by_marker_;
    std::unordered_map<std::string, const Language*> by_extension_;
    std::unordered_map<std::string, const Language*> by_file_name_;
    std::unordered_map<std::string, const Language*> by_interpreter_;
    std::unordered_map<std::string, const Language*> by_name_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_HPP
