#include "analysis/parse/language_registry.hpp"

#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/version.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <string>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

/// Bump when extraction logic changes what FileFacts it produces for the same
/// input: every cached FileFacts keyed by the old value becomes unreachable.
constexpr std::string_view kExtractorRevision = "filefacts-2";

std::string_view tags_source(const LanguageSpec& spec) {
    return spec.rules.tags_query.empty() ? spec.grammar->tags_query
                                         : std::string_view(spec.rules.tags_query);
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

void hash_into(std::string& acc, std::string_view part) {
    acc += std::to_string(part.size());
    acc += ':';
    acc += part;
}

std::uint64_t compute_extractor_version(const LanguageSpec& spec) {
    std::string acc;
    hash_into(acc, ULSP_VERSION_STRING);
    hash_into(acc, kExtractorRevision);
    hash_into(acc, spec.grammar->id);
    hash_into(acc, std::to_string(ts_language_abi_version(spec.grammar->language)));
    if (const auto* meta = ts_language_metadata(spec.grammar->language)) {
        hash_into(acc, std::to_string(meta->major_version) + "." +
                           std::to_string(meta->minor_version) + "." +
                           std::to_string(meta->patch_version));
    }
    hash_into(acc, tags_source(spec));
    const auto& r = spec.rules;
    hash_into(acc, r.facts_query);
    hash_into(acc, r.locals_query);
    hash_into(acc, r.injections_query);
    hash_into(acc, r.qualifier);
    for (const auto& k : r.keywords) {
        hash_into(acc, k.token + "/" + std::to_string(static_cast<int>(k.visibility)) + "/" +
                           std::to_string(k.modifiers));
    }
    for (const auto& w : r.wrappers) {
        hash_into(acc, w);
    }
    hash_into(acc, std::to_string(static_cast<int>(r.name_visibility)));
    hash_into(acc, std::to_string(r.match_limit));
    return core::hash64(acc);
}

// A `definition.x` / `reference.x` / `literal.x` capture extraction cannot
// classify is a rule-authoring bug; surface it when the language is first used.
void validate_vocabulary(const CompiledQuery& q) {
    for (std::uint32_t i = 0; i < q.capture_count(); ++i) {
        const auto name = q.capture_name(i);
        bool ok = true;
        if (name.starts_with("definition.")) {
            ok = extract::def_kind_from_capture(name.substr(11)).has_value();
        } else if (name.starts_with("reference.")) {
            ok = extract::ref_context_from_capture(name.substr(10)).has_value();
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

// Owning vectors, not initializer_lists: an initializer_list member's backing
// array dies with the full-expression that built it (fuzz_extract found that).
struct Detection {
    std::string_view id;
    std::vector<std::string> extensions;
    std::vector<std::string> file_names;
    std::vector<std::string> interpreters;
    std::vector<std::string> aliases;
};

// Detection for the grammars no official plugin serves; they extract with
// their grammar's tags.scm alone.
const std::vector<Detection>& detection_table() {
    static const std::vector<Detection> table{
        Detection{"json", {".json"}, {}, {}, {"jsonc"}},
        Detection{"bash",
                  {".sh", ".bash"},
                  {".bashrc", ".bash_profile"},
                  {"sh", "bash", "zsh", "dash"},
                  {"sh", "shell", "zsh"}},
    };
    return table;
}

std::vector<plugin::Plugin> official_plugins() {
    plugin::LoadOptions options;
    for (const auto& g : grammars()) {
        options.official_grammars.emplace_back(g.id);
    }
    return plugin::load_official_plugins(options);
}

struct Served {
    const plugin::Plugin* plugin = nullptr;
    const plugin::LanguageSpec* language = nullptr;
};

// The plugin language serving each grammar, by id. A plugin language without
// a grammar of the same id, or parsed by another grammar, is a plugin bug.
std::unordered_map<std::string_view, Served> served(const std::vector<plugin::Plugin>& plugins) {
    std::unordered_map<std::string_view, Served> out;
    for (const auto& p : plugins) {
        const auto& grammar = std::get<plugin::OfficialGrammar>(p.manifest.grammar).id;
        for (const auto& lang : p.manifest.languages) {
            if (lang.id != grammar) {
                throw core::InvariantError(
                    "parse::LanguageRegistry::builtin",
                    p.origin + " serves language '" + lang.id + "' with grammar '" + grammar + "'",
                    "give each official grammar its own plugin dir, language id = grammar id");
            }
            out[lang.id] = {.plugin = &p, .language = &lang};
        }
    }
    return out;
}

std::vector<LanguageSpec> builtin_specs() {
    const auto plugins = official_plugins();
    const auto by_grammar = served(plugins);
    std::vector<LanguageSpec> specs;
    for (const auto& grammar : grammars()) {
        if (const auto s = by_grammar.find(grammar.id); s != by_grammar.end()) {
            const auto& lang = *s->second.language;
            specs.push_back({.grammar = &grammar,
                             .rules = extract::rules_from_plugin(*s->second.plugin),
                             .extensions = lang.extensions,
                             .file_names = lang.filenames,
                             .interpreters = lang.shebangs,
                             .aliases = lang.aliases,
                             .imports = s->second.plugin->rules.imports});
            continue;
        }
        const auto& table = detection_table();
        const auto it = std::ranges::find(table, grammar.id, &Detection::id);
        if (it == table.end()) {
            throw core::InvariantError("parse::LanguageRegistry::builtin",
                                       "grammar '" + std::string(grammar.id) +
                                           "' has neither a plugin nor a detection row",
                                       "add plugins/" + std::string(grammar.id) +
                                           "/plugin.lua, or a row to detection_table() in "
                                           "analysis/src/parse/language_registry.cpp");
        }
        specs.push_back({.grammar = &grammar,
                         .rules = {},
                         .extensions = it->extensions,
                         .file_names = it->file_names,
                         .interpreters = it->interpreters,
                         .aliases = it->aliases,
                         .imports = {}});
    }
    return specs;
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

Language::Language(LanguageSpec spec) : spec_(std::move(spec)) {
    if (spec_.grammar == nullptr || spec_.grammar->language == nullptr) {
        throw core::InvariantError("parse::Language", "language spec without a grammar",
                                   "build LanguageSpec from analysis::find_grammar");
    }
    extractor_version_ = compute_extractor_version(spec_);
}

const Language::Compiled& Language::compiled() const {
    std::call_once(once_, [this] {
        const auto id = std::string(this->id());
        const auto* lang = ts_language();
        Compiled c;
        c.tags.emplace(lang, tags_source(spec_), id + " tags.scm");
        validate_vocabulary(*c.tags);
        c.locals_used = c.tags->uses_locals();
        if (!spec_.rules.facts_query.empty()) {
            c.facts.emplace(lang, spec_.rules.facts_query, id + " facts query");
            validate_vocabulary(*c.facts);
            c.locals_used = c.locals_used || c.facts->uses_locals();
        }
        if (!spec_.rules.locals_query.empty()) {
            c.locals.emplace(lang, spec_.rules.locals_query, id + " locals query");
        }
        if (!spec_.rules.injections_query.empty()) {
            c.injections.emplace(lang, spec_.rules.injections_query, id + " injections query");
        }
        compiled_ = std::move(c);
    });
    return compiled_;
}

const CompiledQuery& Language::tags() const {
    const auto& c = compiled();
    if (!c.tags) {
        throw core::InvariantError(
            "parse::Language::tags", "tags query missing after compile",
            "Language::compiled() always compiles tags.scm; this is a bug there");
    }
    return *c.tags;
}

LanguageRegistry::LanguageRegistry(std::vector<LanguageSpec> specs) {
    auto claim = [](auto& map, std::string key, const Language* lang, std::string_view what) {
        const auto [it, inserted] = map.try_emplace(key, lang);
        if (!inserted && it->second != lang) {
            throw core::ConfigError("parse::LanguageRegistry",
                                    std::string(what) + " '" + key + "' claimed by both '" +
                                        std::string(it->second->id()) + "' and '" +
                                        std::string(lang->id()) + "'",
                                    "remove it from one of the two language specs");
        }
    };
    for (auto& spec : specs) {
        auto lang = std::make_unique<Language>(std::move(spec));
        const auto* l = lang.get();
        if (find(l->id()) != nullptr) {
            throw core::ConfigError("parse::LanguageRegistry",
                                    "duplicate language id '" + std::string(l->id()) + "'",
                                    "register each grammar once");
        }
        languages_.push_back(std::move(lang));
        claim(by_name_, lower(l->id()), l, "name");
        for (const auto& e : l->spec().extensions) {
            claim(by_extension_, lower(e), l, "extension");
        }
        for (const auto& f : l->spec().file_names) {
            claim(by_file_name_, f, l, "file name");
        }
        for (const auto& i : l->spec().interpreters) {
            claim(by_interpreter_, i, l, "interpreter");
        }
        for (const auto& a : l->spec().aliases) {
            claim(by_name_, lower(a), l, "alias");
        }
    }
}

const LanguageRegistry& LanguageRegistry::builtin() {
    static const LanguageRegistry registry(builtin_specs());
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

const Language* LanguageRegistry::detect(std::string_view path, std::string_view head,
                                         const DetectOverrides& overrides) const {
    const std::filesystem::path p{path};
    const auto base = p.filename().string();
    const auto ext = lower(p.extension().string());

    for (const auto& key : {base, ext}) {
        if (key.empty()) {
            continue;
        }
        if (const auto it = overrides.find(key); it != overrides.end()) {
            const auto* lang = find(it->second);
            if (lang == nullptr) {
                throw core::ConfigError("parse::LanguageRegistry::detect",
                                        "override '" + key + "' names unknown language '" +
                                            it->second + "'",
                                        "use a registered language id");
            }
            return lang;
        }
    }
    if (const auto it = by_file_name_.find(base); it != by_file_name_.end()) {
        return it->second;
    }
    if (const auto it = by_extension_.find(ext); !ext.empty() && it != by_extension_.end()) {
        return it->second;
    }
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
