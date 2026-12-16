#include "analysis/parse/language_rules.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/rooted_patterns.hpp"
#include "analysis/types/rules.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "engine/version.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {
namespace {

/// Bump when extraction logic changes what FileFacts it produces for the same
/// input: every cached FileFacts keyed by the old value becomes unreachable.
constexpr std::string_view kExtractorRevision = "filefacts-27";

std::string_view tags_source(const LanguageSpec& spec) {
    return spec.rules.tags_query.empty() ? spec.grammar->tags_query : spec.rules.tags_query.view();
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
    hash_into(acc, r.setter_suffix);
    for (const auto& k : r.keywords) {
        hash_into(acc, k.token + "/" + std::to_string(static_cast<int>(k.visibility)) + "/" +
                           std::to_string(k.modifiers));
    }
    for (const auto& w : r.wrappers) {
        hash_into(acc, w);
    }
    hash_into(acc, std::to_string(static_cast<int>(r.name_visibility)));
    hash_into(acc, std::to_string(r.match_limit));
    const auto& rc = r.receivers;
    hash_into(acc, std::string{"receivers/"} + (rc.arrow ? "a" : "") + (rc.colon ? "c" : "") +
                       (rc.type_call ? "t" : "") + (rc.literal ? "l" : "") +
                       (rc.any_case_literal ? "L" : "") + (rc.new_method ? "n" : "") + "/" +
                       std::to_string(static_cast<int>(rc.declarations)) +
                       (rc.implicit_self ? "/s" : "/") + (rc.directory_package ? "d" : "") +
                       (rc.members_only ? "m" : "") + "/" +
                       std::to_string(static_cast<int>(rc.unseen_names)));
    // Not builtin_type_rules: that would build every language's rules for good.
    if (const auto types = types::builtin_type_fingerprint(spec.grammar->id); !types.empty()) {
        hash_into(acc, types);
    }
    return core::hash64(acc);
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

Language::Language(LanguageSpec spec) : spec_(std::move(spec)) {
    if (spec_.grammar == nullptr || spec_.grammar->language == nullptr) {
        throw core::InvariantError("parse::Language", "language spec without a grammar",
                                   "build LanguageSpec from analysis::find_grammar");
    }
    // The registry loads rules before constructing Language. Queries are the
    // only part deferred to first use.
    extractor_version_ = compute_extractor_version(spec_);
}

LanguageSpec Language::load_rules() const {
    // The spec is fully populated at construction by the registry, so the only
    // work left on first use is compiling queries, which queries() does.
    return spec_;
}

LanguageRules load_rules(const LanguageSpec& spec) {
    return {.rules = spec.rules, .extractor_version = compute_extractor_version(spec)};
}

Queries Language::queries() const {
    const std::lock_guard lock(mutex_);
    if (compiled_ == nullptr) {
        const auto id = std::string(this->id());
        const auto* lang = ts_language();
        const std::string tags(tags_source(spec_));
        auto c = compile_extraction(lang, tags, std::string(spec_.rules.facts_query.view()), id);
        bool local_uses = c->extraction.capture_id("reference.local") != kNoCapture;
        c->locals_used = c->extraction.uses_locals();
        if (const std::optional<CompiledQuery>& rooted = c->rooted; rooted.has_value()) {
            local_uses = local_uses || rooted->capture_id("reference.local") != kNoCapture;
            c->locals_used = c->locals_used || rooted->uses_locals();
        }
        if (spec_.rules.locals_query.empty() && local_uses) {
            throw core::ConfigError("parse::Language",
                                    id + " facts query: @reference.local without a locals query",
                                    "set queries.locals: it says what a local is");
        }
        if (!spec_.rules.locals_query.empty()) {
            c->locals.emplace(lang, spec_.rules.locals_query, id + " locals query");
        }
        if (!spec_.rules.injections_query.empty()) {
            c->injections.emplace(lang, spec_.rules.injections_query, id + " injections query");
        }
        compiled_ = std::move(c);
    }
    return Queries(compiled_);
}

std::shared_ptr<const CompiledQuery> Language::highlights() const {
    if (spec_.highlights.empty()) {
        return nullptr;
    }
    const std::lock_guard lock(mutex_);
    if (highlights_ == nullptr) {
        highlights_ = std::make_shared<const CompiledQuery>(ts_language(), spec_.highlights,
                                                            spec_.origin + " highlights.scm");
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

} // namespace ulsp::analysis::parse
