#include "analysis/parse/language_registry.hpp"

#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/official_languages.hpp"
#include "analysis/parse/rooted_patterns.hpp"
#include "analysis/types/rules.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/official.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <string>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

/// Where a shebang or a modeline can sit.
constexpr std::size_t head_bytes = 4096;

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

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

/// The extensions of a base name in lower case, longest first: ".d.ts", ".ts".
std::vector<std::string> extensions_of(std::string_view base) {
    std::vector<std::string> out;
    for (auto dot = base.find('.', 1); dot != std::string_view::npos;
         dot = base.find('.', dot + 1)) {
        out.push_back(lower(base.substr(dot)));
    }
    return out;
}

// `#!/usr/bin/env -S python3 -u` -> "python3"; `#!/bin/bash` -> "bash".
std::string shebang_program(std::string_view head) {
    if (!head.starts_with("#!")) {
        return {};
    }
    auto line = head.substr(2, head.find('\n') - 2);
    std::vector<std::string_view> words;
    for (std::size_t i = 0; i < line.size();) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        const auto start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
            ++i;
        }
        if (i > start) {
            words.push_back(line.substr(start, i - start));
        }
    }
    std::size_t k = 0;
    auto base = [](std::string_view w) { return w.substr(w.rfind('/') + 1); };
    if (k < words.size() && base(words[k]) == "env") {
        ++k;
        while (k < words.size() &&
               (words[k].starts_with('-') || words[k].find('=') != std::string_view::npos)) {
            ++k;
        }
    }
    if (k >= words.size()) {
        return {};
    }
    auto program = std::string(base(words[k]));
    // python3.12 -> python3
    if (const auto dot = program.find('.');
        dot != std::string::npos && dot > 0 &&
        std::isdigit(static_cast<unsigned char>(program[dot - 1])) != 0) {
        program.resize(dot);
    }
    return program;
}

std::string_view trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

// vim: `vim: set ft=ruby:` / `vim: filetype=ruby`; emacs: `-*- mode: ruby -*-` / `-*- ruby -*-`.
std::string modeline_name(std::string_view head) {
    std::size_t line_start = 0;
    for (int line = 0; line < 5 && line_start < head.size(); ++line) {
        const auto end = std::min(head.find('\n', line_start), head.size());
        const auto text = head.substr(line_start, end - line_start);
        line_start = end + 1;
        if (text.find("vim:") != std::string_view::npos) {
            for (const std::string_view key : {"filetype=", "ft=", "syntax="}) {
                if (const auto at = text.find(key); at != std::string_view::npos) {
                    const auto value = text.substr(at + key.size());
                    return lower(value.substr(0, value.find_first_of(" \t:\r")));
                }
            }
        }
        if (const auto at = text.find("-*-"); at != std::string_view::npos) {
            auto body = text.substr(at + 3);
            body = body.substr(0, body.find("-*-"));
            const auto mode = body.find("mode:");
            if (mode == std::string_view::npos) {
                return lower(trim(body));
            }
            const auto value = trim(body.substr(mode + 5));
            return lower(value.substr(0, value.find_first_of(" \t;")));
        }
    }
    return {};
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

template <class Claims>
void LanguageRegistry::add(std::unique_ptr<Language> language, const Claims& claims) {
    const auto* l = language.get();
    if (find(l->id()) != nullptr) {
        throw core::ConfigError("parse::LanguageRegistry",
                                "duplicate language id '" + std::string(l->id()) + "'",
                                "register each grammar once");
    }
    languages_.push_back(std::move(language));
    const auto claim = [l](auto& map, std::string key, std::string_view what) {
        const auto [it, inserted] = map.try_emplace(std::move(key), l);
        if (!inserted && it->second != l) {
            throw conflict(what, it->first, it->second, l);
        }
    };
    claim(by_name_, lower(l->id()), "name");
    for (const auto& e : claims.extensions) {
        claim(by_extension_, lower(e), "extension");
    }
    for (const auto& e : claims.shared_extensions) {
        const std::vector<std::string> markers(claims.content_markers.begin(),
                                               claims.content_markers.end());
        const auto [it, inserted] =
            by_marker_.try_emplace(lower(e), Claimant{l, plugin::ContentMarkers(markers)});
        if (!inserted) {
            throw conflict("shared_extensions", it->first, it->second.language, l);
        }
    }
    for (const auto& f : claims.file_names) {
        claim(by_file_name_, std::string(f), "file name");
    }
    for (const auto& i : claims.interpreters) {
        claim(by_interpreter_, std::string(i), "interpreter");
    }
    for (const auto& a : claims.aliases) {
        claim(by_name_, lower(a), "alias");
    }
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
        registry.add(std::make_unique<Language>(row, load), row);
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
    static const LanguageRegistry registry;
    return registry;
}

const Language* LanguageRegistry::find(std::string_view id) const noexcept {
    const auto it = std::ranges::find_if(languages_, [&](const auto& l) { return l->id() == id; });
    return it == languages_.end() ? nullptr : it->get();
}

const Language* LanguageRegistry::find_by_name(std::string_view name) const {
    const auto it = by_name_.find(lower(name));
    return it == by_name_.end() ? nullptr : it->second;
}

bool LanguageRegistry::reads_text(std::string_view path) const {
    const auto base = std::filesystem::path{path}.filename().string();
    if (by_file_name_.contains(base)) {
        return false;
    }
    for (const auto& ext : extensions_of(base)) {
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
    const auto extensions = extensions_of(base);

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
    const auto head = text.substr(0, head_bytes);
    if (const auto program = shebang_program(head); !program.empty()) {
        if (const auto it = by_interpreter_.find(program); it != by_interpreter_.end()) {
            return it->second;
        }
    }
    if (const auto name = modeline_name(head); !name.empty()) {
        return find_by_name(name);
    }
    return nullptr;
}

} // namespace ulsp::analysis::parse
