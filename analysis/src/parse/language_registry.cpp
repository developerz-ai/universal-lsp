#include "analysis/parse/language_registry.hpp"

#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/official_languages.hpp"
#include "analysis/parse/language_rules.hpp"
#include "analysis/parse/rooted_patterns.hpp"
#include "analysis/types/rules.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/official.hpp"
#include "language_registry_detect.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

// A `definition.x` / `reference.x` / `literal.x` capture extraction cannot
// classify is a rule-authoring bug; surface it when the language is first used.
void validate_vocabulary(const CompiledQuery& q) {
    for (std::uint32_t i = 0; i < q.capture_count(); ++i) {
        const auto name = q.capture_name(i);
        bool ok = true;
        if (name == "import.namespace") {
            throw core::ConfigError(
                "parse::Language", q.what() + ": @import.namespace is no capture any more",
                "remove it: C++'s `using namespace` is read without a query, and a statement "
                "that loads a module is @import with @import.source");
        }
        if (name.starts_with("definition.")) {
            ok = extract::def_kind_from_capture(name.substr(11)).has_value();
        } else if (name.starts_with("reference.")) {
            ok = name == "reference.skip" || name == "reference.local" ||
                 extract::ref_context_from_capture(name.substr(10)).has_value();
        } else if (name.starts_with("literal.")) {
            ok = std::ranges::find(plugin::literal_kind_names, name.substr(8)) !=
                 plugin::literal_kind_names.end();
        }
        if (!ok) {
            throw core::ConfigError("parse::Language",
                                    q.what() + ": unknown capture @" + std::string(name),
                                    "use a kind/context from analysis/extract/vocabulary.hpp, "
                                    "a literal kind from engine/plugin/compile_rules.hpp");
        }
    }
}

core::ConfigError conflict(std::string_view what, const std::string& key, const Language* first,
                           const Language* second) {
    return {"parse::LanguageRegistry",
            std::string(what) + " '" + key + "' claimed by both '" + std::string(first->id()) +
                "' and '" + std::string(second->id()) + "'",
            "remove it from one of the two language specs"};
}

struct Served {
    const plugin::Plugin* plugin = nullptr;
    const plugin::LanguageSpec* language = nullptr;
};

// The plugin language serving each compiled-in grammar, keyed by grammar id.
std::unordered_map<std::string_view, Served> served(const std::vector<plugin::Plugin>& plugins) {
    std::unordered_map<std::string_view, Served> out;
    for (const auto& p : plugins) {
        const auto& grammar = std::get<plugin::OfficialGrammar>(p.manifest.grammar).id;
        for (const auto& lang : p.manifest.languages) {
            // Official plugins serve one grammar each; key by that grammar so
            // a caller asking by grammar id always finds its rules.
            out[grammar] = {.plugin = &p, .language = &lang};
        }
    }
    return out;
}

/// Builds metadata-only LanguageSpecs from loaded official plugins, for embedders
/// that supply their own plugin set. The default builtin() reads official_rows()
/// instead, so no plugin is loaded there.
/// Rules and queries are deferred to Language::queries() on first use.
[[maybe_unused]] std::vector<LanguageSpec>
builtin_specs_metadata(const std::vector<plugin::Plugin>& plugins) {
    const auto by_grammar = served(plugins);
    std::vector<LanguageSpec> specs;
    for (const auto& grammar : grammars()) {
        if (const auto s = by_grammar.find(grammar.id); s != by_grammar.end()) {
            const auto& lang = *s->second.language;
            const auto& plugin = *s->second.plugin;
            // Metadata only: no Lua state is created and no rule table is
            // compiled here. Language::queries() does that on first use.
            LanguageSpec spec;
            spec.grammar = &grammar;
            spec.highlights =
                extract::query_text(plugin.manifest.query(plugin::QueryKind::highlights));
            spec.origin = plugin.origin;
            spec.extensions = lang.extensions;
            spec.shared_extensions = lang.shared_extensions;
            spec.content_markers = lang.content_markers;
            spec.file_names = lang.filenames;
            spec.interpreters = lang.shebangs;
            spec.aliases = lang.aliases;
            spec.language_id = lang.id;
            spec.plugin_spec = PluginSpec{.manifest = plugin.manifest, .origin = plugin.origin};
            specs.push_back(std::move(spec));
            continue;
        }
        throw core::InvariantError("parse::LanguageRegistry::builtin",
                                   "grammar '" + std::string(grammar.id) + "' has no plugin",
                                   "add plugins/" + std::string(grammar.id) + "/plugin.lua");
    }
    return specs;
}

} // namespace

// tags.scm and the facts query, each divided by where its patterns can start,
// compiled as the two queries a file is run through.
std::shared_ptr<Queries::Compiled> Language::compile_extraction(const TSLanguage* lang,
                                                                const std::string& tags,
                                                                const std::string& facts,
                                                                const std::string& id) {
    try {
        const auto root = root_node_type(lang);
        const auto tag_parts = split_rooted_patterns(tags, root);
        const auto fact_parts = split_rooted_patterns(facts, root);
        const bool divided = !tag_parts.rooted.empty() || !fact_parts.rooted.empty();
        std::string anywhere = tag_parts.anywhere + '\n' + fact_parts.anywhere;
        if (divided) {
            anywhere += "\n(" + root + ") @_root\n";
        }
        auto c = std::make_shared<Queries::Compiled>(
            CompiledQuery(lang, anywhere, id + " extraction query"));
        validate_vocabulary(c->extraction);
        c->first_fact = c->extraction.first_pattern_from(tag_parts.anywhere.size());
        if (divided) {
            c->root_sentinel = c->extraction.pattern_count() - 1;
            const auto& rooted =
                c->rooted.emplace(lang, tag_parts.rooted + '\n' + fact_parts.rooted,
                                  id + " extraction query, patterns at the root");
            validate_vocabulary(rooted);
            c->rooted_first_fact = rooted.first_pattern_from(tag_parts.rooted.size());
        }
        return c;
    } catch (const core::ConfigError&) {
        // Name the file and the offset in it: one of the two fails alone.
        validate_vocabulary(CompiledQuery(lang, tags, id + " tags.scm"));
        validate_vocabulary(CompiledQuery(lang, facts, id + " facts query"));
        throw;
    }
}

Language::Language(LanguageSpec given)
    : spec_(std::move(given)), grammar_(spec_->grammar), origin_(spec_->origin) {
    if (grammar_ == nullptr || grammar_->language == nullptr) {
        throw core::InvariantError("parse::Language", "language spec without a grammar",
                                   "build LanguageSpec from analysis::find_grammar");
    }
    const auto& rules = spec_->rules;
    sources_ = {.tags = rules.tags_query.empty() ? grammar_->tags_query : rules.tags_query.view(),
                .facts = rules.facts_query,
                .locals = rules.locals_query,
                .injections = rules.injections_query,
                .highlights = spec_->highlights};
    const auto* types = types::builtin_type_rules(grammar_->id);
    extractor_version_ = parse::extractor_version(
        *grammar_, sources_,
        extract::rules_fingerprint(rules, types == nullptr ? "" : types::fingerprint(*types)));
}

Language::Language(const OfficialRow& row, OfficialLoader load)
    : row_(&row), load_(load), grammar_(find_grammar(row.id)),
      origin_("plugins/" + std::string(row.dir)) {
    if (grammar_ == nullptr) {
        throw core::InvariantError("parse::Language",
                                   origin_ + " serves '" + std::string(row.id) +
                                       "', which is no grammar of this binary",
                                   "build the language table and the grammars from one checkout");
    }
    const auto file = [&row](std::string_view path) {
        return path.empty() ? std::string_view{} : plugin::official_file(row.dir, path);
    };
    sources_ = {.tags = row.tags.empty() ? grammar_->tags_query : file(row.tags),
                .facts = file(row.facts),
                .locals = file(row.locals),
                .injections = file(row.injections),
                .highlights = file(row.highlights)};
    extractor_version_ = parse::extractor_version(*grammar_, sources_, row.rules);
}

const LanguageSpec& Language::spec() const {
    return spec_ ? *spec_ : load_(*row_).spec;
}

Queries Language::queries() const {
    const std::lock_guard lock(mutex_);
    if (compiled_ == nullptr) {
        const auto id = std::string(this->id());
        const auto* lang = ts_language();
        auto c =
            compile_extraction(lang, std::string(sources_.tags), std::string(sources_.facts), id);
        bool local_uses = c->extraction.capture_id("reference.local") != kNoCapture;
        c->locals_used = c->extraction.uses_locals();
        if (const std::optional<CompiledQuery>& rooted = c->rooted; rooted.has_value()) {
            local_uses = local_uses || rooted->capture_id("reference.local") != kNoCapture;
            c->locals_used = c->locals_used || rooted->uses_locals();
        }
        if (sources_.locals.empty() && local_uses) {
            throw core::ConfigError("parse::Language",
                                    id + " facts query: @reference.local without a locals query",
                                    "set queries.locals: it says what a local is");
        }
        if (!sources_.locals.empty()) {
            c->locals.emplace(lang, sources_.locals, id + " locals query");
        }
        if (!sources_.injections.empty()) {
            c->injections.emplace(lang, sources_.injections, id + " injections query");
        }
        compiled_ = std::move(c);
    }
    return Queries(compiled_);
}

std::shared_ptr<const CompiledQuery> Language::highlights() const {
    if (sources_.highlights.empty()) {
        return nullptr;
    }
    const std::lock_guard lock(mutex_);
    if (highlights_ == nullptr) {
        highlights_ = std::make_shared<const CompiledQuery>(ts_language(), sources_.highlights,
                                                            origin_ + " highlights.scm");
    }
    return highlights_;
}

void Language::drop_queries() const noexcept {
    std::shared_ptr<const Queries::Compiled> dropped;
    std::shared_ptr<const CompiledQuery> dropped_highlights;
    const std::lock_guard lock(mutex_);
    dropped.swap(compiled_); // freed after the lock, unless a handle still holds it
    dropped_highlights.swap(highlights_);
}

bool Language::queries_compiled() const noexcept {
    const std::lock_guard lock(mutex_);
    return compiled_ != nullptr;
}

void LanguageRegistry::drop_queries() const noexcept {
    for (const auto& language : languages_) {
        language->drop_queries();
    }
}

std::vector<LanguageSpec>
LanguageRegistry::build_from_plugins(const std::vector<PluginSpec>& plugin_specs) {
    std::vector<LanguageSpec> specs;
    for (const auto& spec : plugin_specs) {
        // Build a Plugin from the spec's manifest to load rules
        const plugin::Plugin plugin = plugin::load_plugin(
            spec.origin,
            [&](std::string_view) -> std::optional<std::string> { return std::nullopt; },
            plugin::LoadOptions{.official_grammars = {}});
        for (const auto& lang : spec.manifest.languages) {
            if (const auto* grammar = analysis::find_grammar(lang.id)) {
                specs.push_back(language_spec(plugin, grammar, lang));
            }
        }
    }
    return specs;
}

template <class Claims>
void LanguageRegistry::add(std::unique_ptr<Language> language, const Claims& claims) {
    const auto* l = language.get();
    if (find(l->id()) != nullptr) {
        throw core::ConfigError("parse::LanguageRegistry",
                                "duplicate language id '" + std::string(l->id()) + "'",
                                "register each grammar once");
    }
    const auto claim = [l](auto& map, std::string key, std::string_view what) {
        const auto [it, inserted] = map.try_emplace(std::move(key), l);
        if (!inserted && it->second != l) {
            throw conflict(what, it->first, it->second, l);
        }
    };
    claim(by_name_, detect::normalize(l->id()), "name");
    extractor_versions_.emplace_back(std::string(l->id()), l->extractor_version());
    if constexpr (std::is_same_v<Claims, LanguageSpec>) {
        const auto& spec = static_cast<const LanguageSpec&>(claims);
        const std::string_view tags =
            spec.rules.tags_query.empty() ? spec.grammar->tags_query : spec.rules.tags_query.view();
        metadata_.push_back(
            metadata_of(spec, tags.empty() ? "syntax" : "structure", spec.extractor_version));
    }
    for (const auto& f : claims.file_names) {
        claim(by_file_name_, std::string(f), "file name");
    }
    for (const auto& i : claims.interpreters) {
        claim(by_interpreter_, std::string(i), "interpreter");
    }
    for (const auto& a : claims.aliases) {
        claim(by_name_, detect::normalize(a), "alias");
    }
    languages_.push_back(std::move(language));
}

LanguageRegistry::LanguageRegistry(std::vector<LanguageSpec> specs) {
    for (auto& spec : specs) {
        auto language = std::make_unique<Language>(std::move(spec));
        const auto& claims = language->spec();
        add(std::move(language), claims);
    }
}

LanguageRegistry LanguageRegistry::official(OfficialLoader load) {
    LanguageRegistry registry(std::vector<LanguageSpec>{});
    for (const auto& row : official_rows()) {
        const auto* grammar = find_grammar(row.id);
        if (grammar == nullptr) {
            throw core::InvariantError(
                "parse::LanguageRegistry::official",
                "official language '" + std::string(row.id) + "' has no compiled grammar",
                "build the language table and the grammars from one checkout");
        }
        // Metadata-only: the row names the plugin, but nothing is loaded and no
        // Lua state is created until Language::queries() or load_rules() is used.
        LanguageSpec spec;
        spec.grammar = grammar;
        spec.origin = "plugins/" + std::string(row.dir);
        spec.extensions = {row.extensions.begin(), row.extensions.end()};
        spec.shared_extensions = {row.shared_extensions.begin(), row.shared_extensions.end()};
        spec.content_markers = {row.content_markers.begin(), row.content_markers.end()};
        spec.file_names = {row.file_names.begin(), row.file_names.end()};
        spec.interpreters = {row.interpreters.begin(), row.interpreters.end()};
        spec.aliases = {row.aliases.begin(), row.aliases.end()};
        spec.language_id = std::string(row.id);
        auto language = std::make_unique<Language>(row, load);
        registry.metadata_.push_back(
            metadata_of(spec, row.types ? "type" : "syntax", language->extractor_version()));
        registry.extractor_versions_.emplace_back(std::string(row.id),
                                                  language->extractor_version());
        registry.add(std::move(language), spec);
    }
    return registry;
}

LanguageRegistry::LanguageRegistry() {
    for (const auto& grammar : grammars()) {
        const auto* row = find_official_row(grammar.id);
        if (row == nullptr) {
            throw core::InvariantError("parse::LanguageRegistry::builtin",
                                       "grammar '" + std::string(grammar.id) + "' has no plugin",
                                       "add plugins/" + std::string(grammar.id) + "/plugin.lua");
        }
        add(std::make_unique<Language>(*row), *row);
    }
}

const LanguageRegistry& LanguageRegistry::builtin() {
    // Metadata comes from the compiled-in rows; no plugin is loaded and no Lua
    // state is created. Rules compile on first use in Language::queries().
    static const LanguageRegistry registry = official(official_language);
    return registry;
}

const Language* LanguageRegistry::find(std::string_view id) const noexcept {
    const auto it = std::ranges::find_if(languages_, [&](const auto& l) { return l->id() == id; });
    return it == languages_.end() ? nullptr : it->get();
}

const Language* LanguageRegistry::find_by_name(std::string_view name) const {
    const auto it = by_name_.find(detect::normalize(name));
    return it == by_name_.end() ? nullptr : it->second;
}

bool LanguageRegistry::reads_text(std::string_view path) const {
    const auto base = std::filesystem::path{path}.filename().string();
    if (by_file_name_.contains(base)) {
        return false;
    }
    for (const auto& ext : detect::extensions(base)) {
        if (by_marker_.contains(ext)) {
            return true;
        }
        if (by_extension_.contains(ext)) {
            return false;
        }
    }
    return true;
}

const Language* LanguageRegistry::detect(std::string_view path, std::string_view text,
                                         const DetectOverrides& overrides) const {
    const auto base = std::filesystem::path{path}.filename().string();
    const auto extensions = detect::extensions(base);

    const auto overridden = [&](const std::string& key) -> const Language* {
        const auto it = overrides.find(key);
        if (it == overrides.end()) {
            return nullptr;
        }
        const auto* lang = find(it->second);
        if (lang == nullptr) {
            throw core::ConfigError("parse::LanguageRegistry::detect",
                                    "override '" + key + "' names unknown language '" + it->second +
                                        "'",
                                    "use a registered language id");
        }
        return lang;
    };
    if (const auto* lang = overridden(base)) {
        return lang;
    }
    for (const auto& ext : extensions) {
        if (const auto* lang = overridden(ext)) {
            return lang;
        }
    }
    if (const auto it = by_file_name_.find(base); it != by_file_name_.end()) {
        return it->second;
    }
    for (const auto& ext : extensions) {
        if (const auto it = by_marker_.find(ext);
            it != by_marker_.end() && it->second.markers.found_in(text)) {
            return it->second.language;
        }
        if (const auto it = by_extension_.find(ext); it != by_extension_.end()) {
            return it->second;
        }
    }
    const auto head = text.substr(0, detect::head_limit());
    if (const auto program = detect::interpreter(head); !program.empty()) {
        if (const auto it = by_interpreter_.find(program); it != by_interpreter_.end()) {
            return it->second;
        }
    }
    if (const auto name = detect::modeline(head); !name.empty()) {
        return find_by_name(name);
    }
    return nullptr;
}

} // namespace ulsp::analysis::parse
