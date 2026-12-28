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
// A language's id is its own, not its grammar's: an installed plugin may serve
// `starlark` on the Python grammar (parse/plugin_languages.hpp). An official
// plugin's id is its grammar's; the build refuses one whose ids differ.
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
#include "analysis/parse/extractor_version.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/route_patterns.hpp"
#include "analysis/types/rule_index.hpp"
#include "engine/core/error.hpp"
#include "engine/core/once.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "engine/plugin/content_markers.hpp"
#include "engine/plugin/registry.hpp"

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

/// Where a language's Lua callbacks run: the plugin::Registry its plugin was
/// loaded into, within that registry's budget. Empty for a language whose
/// plugin has none.
class PluginCallbacks {
public:
    PluginCallbacks() = default;

    /// `plugin` must be one of `registry`'s plugins.
    PluginCallbacks(std::shared_ptr<const plugin::Registry> registry, const plugin::Plugin& plugin)
        : registry_(std::move(registry)), plugin_(&plugin) {}

    /// Runs `callback` on this thread's Lua state (plugin::Registry::call): a
    /// Lua error or an overrun budget is the error, which the caller reads as
    /// "unknown". Throws InvariantError when there is no plugin to call.
    core::Result<plugin::Value> call(plugin::CallbackRef callback,
                                     std::span<const plugin::Value> args) const;

private:
    std::shared_ptr<const plugin::Registry> registry_;
    const plugin::Plugin* plugin_ = nullptr;
};

struct LanguageSpec {
    /// The language's id; empty: its grammar's.
    std::string id{};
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
    /// The plugin's `autoload`, `associations` and `actions` tables, which resolution reads.
    plugin::AutoloadRules autoload{};
    plugin::AssociationRules associations{};
    plugin::ActionRules actions{};
    /// The plugin's `entrypoints` table: where execution starts, so code only
    /// they reach is not reported as unreferenced.
    plugin::EntrypointRules entrypoints;
    /// The plugin's `tests` table: the files a runner is given, and what a framework hands them.
    plugin::TestRules tests{};
    /// The plugin's `types` table indexed against the grammar; null: no Tier 3.
    std::shared_ptr<const types::RuleIndex> types{};
    plugin::CompletionRules completion{};
    PluginCallbacks callbacks{};
    /// Hashed into the extractor version beside the rules: an installed plugin's
    /// plugin.lua, where its import resolvers, callbacks and claims live, so a new
    /// version of it re-extracts and re-resolves its files. Empty for an official
    /// language, whose version must not move with this field.
    std::string identity{};
};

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

    /// The facts query's patterns for routes (parse/route_patterns.hpp), compiled
    /// now if they are not; nullptr when `source` can hold no route, or the
    /// language has none. Thread-safe; throws ConfigError as compiling does.
    const CompiledQuery* routes(std::string_view source) const {
        return compiled_->routes.empty() || !compiled_->route_text.found_in(source) ? nullptr
                                                                                    : &routes();
    }

    /// Same, whatever the file. Throws InvariantError for a language without any.
    const CompiledQuery& routes() const;

    bool has_routes() const { return !compiled_->routes.empty(); }

    /// The pattern of extraction() that matches every node of the root's type
    /// and nothing else (kNoCapture without rooted()). A match that is not the
    /// tree's root says the type also occurs below it — an error recovery put
    /// it there — and rooted() must then run without a depth limit.
    std::uint32_t root_sentinel() const { return compiled_->root_sentinel; }

    /// Whether `pattern` of extraction() is one of the extractor's own, whose
    /// matches go to extract/type_parameters.hpp.
    bool type_parameters(std::uint32_t pattern) const {
        return pattern >= compiled_->first_type_parameters;
    }

    /// The locals query when tags or facts use `#is? local`; nullptr otherwise,
    /// so a language pays for scope analysis only when a predicate reads it.
    const CompiledQuery* locals() const { return compiled_->locals_used ? scope_query() : nullptr; }

    /// Language::scope_query(); nullptr: the language has none.
    const CompiledQuery* scope_query() const { return compiled_->locals.get(); }

    const CompiledQuery* injections() const { return compiled_->injections.get(); }

    /// To show the nodes of one tree to; nullopt when the language has no injections().
    std::optional<InjectionNodes> injection_nodes() const { return compiled_->injection_nodes; }

private:
    friend class Language;

    struct Compiled {
        explicit Compiled(CompiledQuery q) : extraction(std::move(q)) {}

        CompiledQuery extraction;
        std::uint32_t first_fact = 0;
        std::optional<CompiledQuery> rooted;
        std::uint32_t rooted_first_fact = 0;
        std::uint32_t root_sentinel = kNoCapture;
        std::uint32_t first_type_parameters = kNoCapture;
        std::shared_ptr<const CompiledQuery> locals;
        std::shared_ptr<const CompiledQuery> injections;
        std::optional<InjectionNodes> injection_nodes;
        bool locals_used = false;
        const TSLanguage* language = nullptr;
        std::string name;   // the language's, for the route query's errors
        std::string routes; // its text
        RouteText route_text;
        mutable core::Once routes_once;
        mutable std::unique_ptr<const CompiledQuery> route_query;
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

    std::string_view id() const noexcept { return id_; }

    const Grammar& grammar() const noexcept { return *grammar_; }

    const TSLanguage* ts_language() const noexcept { return grammar_->language; }

    /// The query texts. Loads no plugin.
    const QuerySources& sources() const noexcept { return sources_; }

    /// What the language was declared with. A built-in language's plugin is loaded now if
    /// it was not: PluginError when it does not load. Thread-safe; the reference is valid
    /// as long as this language.
    const LanguageSpec& spec() const;

    const extract::ExtractionRules& rules() const { return spec().rules; }

    /// The type rules (Tier 3), or null. Loads a built-in language's plugin when
    /// it has any, as spec() does.
    const types::RuleIndex* type_rules() const;

    /// Whether type_rules() is non-null. Loads no plugin.
    bool has_type_rules() const noexcept;

    /// Whether `name`, a method of a type named `type`, runs when an instance of it is
    /// made (`receivers.constructors`). Loads no plugin.
    bool constructs(std::string_view name, std::string_view type) const;

    /// What those methods are called; `@type`: as their type is. Loads no plugin.
    std::span<const std::string> constructors() const noexcept { return constructors_; }

    /// What it has in common with the languages that see its definitions and it theirs
    /// (`receivers.family`); its id when it is alone. Loads no plugin.
    std::string_view family() const noexcept { return family_; }

    /// What stands between a type and a method of its instances, where a method of the type
    /// itself is written another way (`receivers.instance_separator`); "" for no such
    /// notation. Loads no plugin.
    std::string_view instance_separator() const noexcept { return instance_separator_; }

    /// Which of its definitions code of any other language may use by their bare name
    /// (`receivers.foreign_names`). Loads no plugin.
    extract::ForeignNames foreign_names() const noexcept { return foreign_names_; }

    const plugin::CompletionRules& completion() const { return spec().completion; }

    const PluginCallbacks& callbacks() const { return spec().callbacks; }

    /// The compiled queries, compiled now if they are not (first use, or
    /// after drop_queries). Thread-safe.
    Queries queries() const;

    /// What says which scope a name is in, for a LocalsIndex: the locals query without the
    /// patterns that only say where a name is used (names_query() has them). And what says
    /// which other language a text is. Each compiled when it is first asked for, also where
    /// queries() are not: a command that asks once and ends needs no more of them.
    /// nullptr: the language has none. Thread-safe; throws ConfigError as compiling does.
    std::shared_ptr<const CompiledQuery> scope_query() const;
    std::shared_ptr<const CompiledQuery> injections_query() const;

    /// The plugin's highlights.scm, compiled on first use like queries(), but
    /// apart from them: indexing never needs it. nullptr: the plugin has none.
    /// Throws ConfigError naming the plugin and file. Thread-safe.
    std::shared_ptr<const CompiledQuery> highlights() const;

    /// The whole locals query, for a LocalNames: compiled on first use, as
    /// highlights() is, for an editor alone. nullptr: the language has none.
    std::shared_ptr<const CompiledQuery> names_query() const;

    /// Releases this language's compiled queries; handles already taken keep
    /// theirs. Thread-safe.
    void drop_queries() const noexcept;

    bool queries_compiled() const noexcept;

    /// parse::extractor_version of this language. Loads no plugin.
    std::uint64_t extractor_version() const noexcept { return extractor_version_; }

private:
    /// tags.scm and the facts query as the queries a file is run through.
    static std::shared_ptr<Queries::Compiled> compile_extraction(const TSLanguage* lang,
                                                                 const std::string& tags,
                                                                 const std::string& facts,
                                                                 const std::string& id);
    /// The same for a caller that holds mutex_.
    std::shared_ptr<const CompiledQuery> scope_locked() const;
    std::shared_ptr<const CompiledQuery> injections_locked() const;

    /// A built-in language's row; nullptr when spec_ was given.
    const OfficialRow* row_ = nullptr;
    OfficialLoader load_ = nullptr;
    std::optional<LanguageSpec> spec_;
    const Grammar* grammar_;
    std::string id_;
    QuerySources sources_;
    std::vector<std::string> constructors_;
    std::string family_;
    std::string instance_separator_;
    extract::ForeignNames foreign_names_ = extract::ForeignNames::none;
    /// The plugin, "plugins/go", to name in a query's errors.
    std::string origin_;
    std::uint64_t extractor_version_ = 0;
    mutable std::mutex mutex_;
    mutable std::shared_ptr<const Queries::Compiled> compiled_;
    mutable std::shared_ptr<const CompiledQuery> scope_;
    mutable std::shared_ptr<const CompiledQuery> injections_;
    mutable std::shared_ptr<const CompiledQuery> highlights_;
    mutable std::shared_ptr<const CompiledQuery> names_;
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
    /// Loads no plugin: each Language does that on its own first use.
    ///
    /// A workspace's languages are this plus what its ulsp.lock installs: code
    /// that answers for a workspace reads ITS registry (the snapshot's, the
    /// document's), never this one. scripts/lint/builtin-languages.ts holds the
    /// few places that may call it.
    static const LanguageRegistry& builtin();

    /// `base`'s languages, the very objects (their compiled queries are shared),
    /// and the languages of `more` after them. Throws ConfigError as the
    /// constructor does when one of `more` claims what another language does.
    static std::shared_ptr<const LanguageRegistry> extend(const LanguageRegistry& base,
                                                          std::vector<LanguageSpec> more);

    const Language* find(std::string_view id) const noexcept;

    /// Language::family of the language `id`; of one that is not here, `id`.
    std::string_view family(std::string_view id) const noexcept {
        const auto* language = find(id);
        return language == nullptr ? id : language->family();
    }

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

    /// A language claims files called as `path` is, whatever their text.
    bool claims_name(std::string_view path) const;

    std::span<const std::shared_ptr<const Language>> languages() const noexcept {
        return languages_;
    }

    /// Language::drop_queries for every language: a process with nothing to
    /// parse hands their heap back.
    void drop_queries() const noexcept;

private:
    /// The built-in languages, in the order of analysis::grammars().
    LanguageRegistry();

    /// Enters `language` under every name `claims` (its LanguageSpec or OfficialRow) lists.
    template <class Claims>
    void add(std::shared_ptr<const Language> language, const Claims& claims);

    /// The language a shared extension's file is in when its text says so.
    struct Claimant {
        const Language* language;
        plugin::ContentMarkers markers;
    };

    std::vector<std::shared_ptr<const Language>> languages_;
    std::unordered_map<std::string, Claimant> by_marker_;
    std::unordered_map<std::string, const Language*> by_extension_;
    std::unordered_map<std::string, const Language*> by_file_name_;
    std::unordered_map<std::string, const Language*> by_interpreter_;
    std::unordered_map<std::string, const Language*> by_name_;
};

/// `registry` without ownership: for one that outlives every holder (builtin(),
/// a test's own), where an owner is expected.
std::shared_ptr<const LanguageRegistry> borrowed(const LanguageRegistry& registry);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_HPP
