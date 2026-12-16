// docs/plugins/languages.md is generated from the registry (the grammars this
// binary ships and the official plugins that serve them); this is its --check.
// On drift, regenerate:
//   ULSP_REGENERATE=1 ctest --preset dev -R plugins_languages_doc
#include "analysis/grammars.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp {
namespace {

constexpr std::size_t kColumns = 7;
using Row = std::array<std::string, kColumns>;

std::string join(const std::vector<std::string>& parts, bool code) {
    std::string out;
    for (const auto& part : parts) {
        out += (out.empty() ? "" : ", ") + (code ? "`" + part + "`" : part);
    }
    return out.empty() ? "—" : out;
}

// Display width: every cell is ASCII but the em dash (3 bytes, 1 column).
std::size_t width(std::string_view cell) {
    std::size_t n = 0;
    for (const char c : cell) {
        n += (static_cast<unsigned char>(c) & 0xC0U) != 0x80U ? 1 : 0;
    }
    return n;
}

std::string table(const Row& header, const std::vector<Row>& rows) {
    std::array<std::size_t, kColumns> widths{};
    for (std::size_t c = 0; c < kColumns; ++c) {
        widths[c] = width(header[c]);
        for (const auto& row : rows) {
            widths[c] = std::max(widths[c], width(row[c]));
        }
    }
    const auto line = [&](const Row& row) {
        std::string out = "|";
        for (std::size_t c = 0; c < kColumns; ++c) {
            out += " " + row[c] + std::string(widths[c] - width(row[c]), ' ') + " |";
        }
        return out + "\n";
    };
    std::string out = line(header) + "|";
    for (const auto w : widths) {
        out += " " + std::string(w, '-') + " |";
    }
    out += "\n";
    for (const auto& row : rows) {
        out += line(row);
    }
    return out;
}

// ADR 0005: scopes make a language T2; definitions and references from a tags
// query (the plugin's or its grammar's) make it T1+tags.
std::string level(const plugin::Plugin& p, const analysis::Grammar& grammar) {
    if (!p.rules.scopes.scope_nodes.empty()) {
        return "T2";
    }
    const bool tags =
        !p.manifest.query(plugin::QueryKind::tags).empty() || !grammar.tags_query.empty();
    return tags ? "T1+tags" : "T1";
}

std::string imports(const plugin::ImportRules& rules) {
    if (!rules.resolvers.empty()) {
        std::vector<std::string> kinds;
        for (const auto& r : rules.resolvers) {
            const std::string kind(plugin::resolver_kind_names[static_cast<std::size_t>(r.kind)]);
            if (std::ranges::find(kinds, kind) == kinds.end()) {
                kinds.push_back(kind);
            }
        }
        return join(kinds, false);
    }
    return rules.calls.empty() && rules.nodes.empty() ? "—" : "form only";
}

std::string render() {
    plugin::LoadOptions options;
    for (const analysis::Grammar& g : analysis::grammars()) {
        options.official_grammars.emplace_back(g.id);
    }
    std::vector<Row> rows;
    for (const plugin::Plugin& p : plugin::load_official_plugins(options)) {
        const auto& grammar_id = std::get<plugin::OfficialGrammar>(p.manifest.grammar).id;
        const analysis::Grammar& grammar = *analysis::find_grammar(grammar_id);
        std::vector<std::string> queries;
        for (std::size_t k = 0; k < plugin::query_kind_names.size(); ++k) {
            if (!p.manifest.queries[k].empty()) {
                queries.emplace_back(plugin::query_kind_names[k]);
            }
        }
        std::vector<std::string> literals;
        for (const auto& rule : p.rules.string_literals) {
            const std::string kind(plugin::literal_kind_names[static_cast<std::size_t>(rule.kind)]);
            if (std::ranges::find(literals, kind) == literals.end()) {
                literals.push_back(kind);
            }
        }
        const bool tests = !p.rules.test_markers.files.empty() ||
                           !p.rules.test_markers.calls.empty() ||
                           !p.rules.test_markers.function_prefixes.empty() ||
                           !p.rules.test_markers.annotations.empty();
        for (const plugin::LanguageSpec& language : p.manifest.languages) {
            std::vector<std::string> files = language.extensions;
            files.insert(files.end(), language.filenames.begin(), language.filenames.end());
            rows.push_back({"`" + language.id + "`", level(p, grammar), join(files, true),
                            join(queries, false), imports(p.rules.imports), tests ? "yes" : "—",
                            join(literals, false)});
        }
    }
    std::ranges::sort(rows, {}, [](const Row& row) { return row[0]; });

    std::string out =
        "<!-- Generated from the plugin registry by tests/plugins/languages_doc_test.cpp. Do not "
        "edit: ULSP_REGENERATE=1 ctest --preset dev -R plugins_languages_doc rewrites it. -->\n\n"
        "# Languages\n\n";
    out += std::to_string(rows.size()) +
           " languages and formats ship in the binary: a grammar row in "
           "`third_party/manifest.json` plus `plugins/<id>/`. Levels are those of "
           "[ADR 0005](../architecture/decisions/0005-language-tiers-deep-and-breadth.md): "
           "`T1+tags` is highlights, folds, outline, and definitions and references from the "
           "tags query; `T2` adds lexical scopes. No language claims T4 yet. How to write or "
           "promote a plugin: [authoring.md](authoring.md).\n\n"
           "Imports: `form only` means import statements are extracted and resolved natively "
           "or not at all; `relative`, `rooted`, `module` and `callback` are the plugin's own "
           "`imports.resolvers`. Mentions are the `string_literals` kinds the plugin "
           "declares.\n\n";
    out += table({"Language", "Level", "Files", "Queries", "Imports", "Tests", "Mentions"}, rows);
    return out;
}

TEST(PluginsLanguagesDoc, MatchesTheRegistry) {
    const std::string path = ULSP_LANGUAGES_DOC;
    const std::string rendered = render();
    const char* regenerate =
        std::getenv("ULSP_REGENERATE"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    if (regenerate != nullptr && std::string_view(regenerate) == "1") {
        std::ofstream(path, std::ios::binary) << rendered;
    }
    const std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in) << path << " is missing; run with ULSP_REGENERATE=1 to write it";
    std::stringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str(), rendered)
        << path << " is stale; regenerate: ULSP_REGENERATE=1 ctest --preset dev -R "
        << "plugins_languages_doc";
}

} // namespace
} // namespace ulsp
