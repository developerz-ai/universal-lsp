// Compiles the queries a file is extracted with (extraction_text.hpp) and refuses a capture
// the extractor does not know.
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/error.hpp"
#include "extraction_text.hpp"

#include <algorithm>
#include <memory>
#include <string>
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
        if (name.starts_with("definition.") && name != "definition.until" &&
            name != "definition.skip" && name != "definition.implicit") {
            if (!extract::def_kind_from_capture(name.substr(11))) {
                std::string kinds;
                for (const auto kind : plugin::definition_kind_names) {
                    kinds += (kinds.empty() ? "" : ", ") + std::string(kind);
                }
                throw core::ConfigError(
                    "parse::Language", q.what() + ": unknown kind @" + std::string(name),
                    "a definition is one of: " + kinds + " (docs/plugins/kinds.md)");
            }
        } else if (name.starts_with("reference.")) {
            ok = name == "reference.skip" || name == "reference.skip.unowned" ||
                 name == "reference.local" || name == "reference.tokens" ||
                 name == "reference.path" || name == "reference.provided.not" ||
                 extract::ref_context_from_capture(name.substr(10)).has_value();
        } else if (name.starts_with("route.")) {
            ok = std::ranges::find(extract::route_captures, name.substr(6)) !=
                 extract::route_captures.end();
        } else if (name.starts_with("literal.")) {
            ok = std::ranges::find(plugin::literal_kind_names, name.substr(8)) !=
                 plugin::literal_kind_names.end();
        }
        if (!ok) {
            throw core::ConfigError("parse::Language",
                                    q.what() + ": unknown capture @" + std::string(name),
                                    "use a context from analysis/extract/vocabulary.hpp, "
                                    "a literal kind from engine/plugin/compile_rules.hpp");
        }
    }
}

} // namespace

// The two queries a file is run through, and the text of the third, for its routes.
std::shared_ptr<Queries::Compiled> Language::compile_extraction(const TSLanguage* lang,
                                                                const std::string& tags,
                                                                const std::string& all_facts,
                                                                const std::string& id) {
    try {
        auto text = extraction_text(lang, tags, all_facts, id);
        const bool divided = !text.rooted.empty();
        auto c = std::make_shared<Queries::Compiled>(
            CompiledQuery(lang, text.anywhere, id + " extraction query"));
        validate_vocabulary(c->extraction);
        c->first_fact = c->extraction.first_pattern_from(text.facts_at);
        c->first_type_parameters =
            c->extraction.first_pattern_from(text.own_at) + (divided ? 1 : 0);
        if (divided) {
            c->root_sentinel = c->first_type_parameters - 1;
            const auto& rooted = c->rooted.emplace(lang, text.rooted,
                                                   id + " extraction query, patterns at the root");
            validate_vocabulary(rooted);
            c->rooted_first_fact = rooted.first_pattern_from(text.rooted_facts_at);
        }
        c->language = lang;
        c->name = id;
        c->routes = std::move(text.routes);
        c->route_text = std::move(text.route_text);
        return c;
    } catch (const core::ConfigError&) {
        // Name the file and the offset in it: one of the two fails alone.
        validate_vocabulary(CompiledQuery(lang, tags, id + " tags.scm"));
        validate_vocabulary(CompiledQuery(lang, all_facts, id + " facts query"));
        throw;
    }
}

const CompiledQuery& Queries::routes() const {
    const auto& c = *compiled_;
    if (c.routes.empty()) {
        throw core::InvariantError("parse::Queries::routes",
                                   "this language's facts query has no route pattern",
                                   "ask has_routes() first");
    }
    c.routes_once.call([&c] {
        const TimeLimit::Pause pause;
        auto query = std::make_unique<const CompiledQuery>(
            c.language, c.routes, c.name + " facts query, patterns of routes");
        validate_vocabulary(*query);
        c.route_query = std::move(query);
    });
    return *c.route_query;
}

} // namespace ulsp::analysis::parse
