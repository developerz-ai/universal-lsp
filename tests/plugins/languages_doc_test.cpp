// docs/plugins/languages.md is generated from the registry (the grammars this binary
// ships and the official plugins that serve them); this is its --check. On drift,
// regenerate:
//   ULSP_REGENERATE=1 ctest --preset dev -R plugins_languages_doc
// The README's table is made of that page: scripts/readme.test.ts.
#include "analysis/grammars.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp {
namespace {

using Row = std::vector<std::string>;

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
    std::vector<std::size_t> widths(header.size());
    for (std::size_t c = 0; c < header.size(); ++c) {
        widths[c] = width(header[c]);
        for (const auto& row : rows) {
            widths[c] = std::max(widths[c], width(row[c]));
        }
    }
    const auto line = [&](const Row& row) {
        std::string out = "|";
        for (std::size_t c = 0; c < header.size(); ++c) {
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

/// Whether `query` holds `capture`, comments aside.
bool captures(std::string_view query, std::string_view capture) {
    for (std::size_t at = 0; at < query.size();) {
        const auto end = std::min(query.find('\n', at), query.size());
        const auto line = query.substr(at, end - at);
        if (line.substr(0, line.find(';')).find(capture) != std::string_view::npos) {
            return true;
        }
        at = end + 1;
    }
    return false;
}

std::string imports(const plugin::Plugin& p) {
    std::vector<std::string> kinds;
    for (const auto& r : p.rules.imports.resolvers) {
        const std::string kind(plugin::resolver_kind_names[static_cast<std::size_t>(r.kind)]);
        if (std::ranges::find(kinds, kind) == kinds.end()) {
            kinds.push_back(kind);
        }
    }
    if (kinds.empty() && captures(p.manifest.query(plugin::QueryKind::facts), "@import")) {
        return "native";
    }
    return join(kinds, false);
}

/// What an editor underlines beyond a syntax error, from the rules that allow it.
std::vector<std::string> diagnostics(const plugin::Plugin& p) {
    std::vector<std::string> out;
    if (p.rules.types && p.rules.types->strict_arity) {
        out.emplace_back("arity");
    }
    if (p.rules.types && p.rules.types->closed_classes) {
        out.emplace_back("members");
    }
    return out;
}

std::string render() {
    plugin::LoadOptions options;
    for (const analysis::Grammar& g : analysis::grammars()) {
        options.official_grammars.emplace_back(g.id);
    }
    std::vector<Row> rows;
    for (const plugin::Plugin& p : plugin::load_official_plugins(options)) {
        std::vector<std::string> queries;
        for (std::size_t k = 0; k < plugin::query_kind_names.size(); ++k) {
            if (!p.manifest.queries[k].empty()) {
                queries.emplace_back(plugin::query_kind_names[k]);
            }
        }
        const std::string& facts = p.manifest.query(plugin::QueryKind::facts);
        std::vector<std::string> literals;
        for (const std::string_view kind : plugin::literal_kind_names) {
            if (captures(facts, "@literal." + std::string(kind))) {
                literals.emplace_back(kind);
            }
        }
        for (const plugin::LanguageSpec& language : p.manifest.languages) {
            std::vector<std::string> files = language.extensions;
            files.insert(files.end(), language.filenames.begin(), language.filenames.end());
            const auto* registered = analysis::parse::LanguageRegistry::builtin().find(language.id);
            rows.push_back({"`" + language.id + "`",
                            std::string(indexer::declared_tier(*registered)), join(files, true),
                            join(queries, false), imports(p),
                            captures(facts, "@test") ? "yes" : "—", join(literals, false),
                            join(diagnostics(p), false)});
        }
    }
    std::ranges::sort(rows, {}, [](const Row& row) { return row[0]; });

    std::string out =
        "<!-- Generated from the plugin registry by tests/plugins/languages_doc_test.cpp. Do not "
        "edit: ULSP_REGENERATE=1 ctest --preset dev -R plugins_languages_doc rewrites it. -->\n\n"
        "# Languages\n\n";
    out +=
        std::to_string(rows.size()) +
        " languages and formats ship in the binary: a grammar row in "
        "`third_party/manifest.json` plus `plugins/<id>/`. How to write or promote a plugin: "
        "[authoring.md](authoring.md).\n\n"
        "Tier is how deep a language goes "
        "([tiers.md](../architecture/tiers.md)), and what `ulsp status` reports. `syntax`: "
        "highlighting, outline, symbols, and definitions and references by name, so an edge is "
        "a candidate. `structure`: lexical scopes too. `semantics`: type rules too.\n\n"
        "Imports: `native` means the engine resolves them the way the language's own tools do, or "
        "not at all; `relative`, `rooted`, `module` and `callback` are the plugin's own "
        "`imports.resolvers`. Tests: a test is marked as one by a `@test` capture; elsewhere "
        "only its path says so. Mentions are the strings extracted, by `@literal.<kind>` "
        "capture. Diagnostics, beside syntax errors, which every language reports: `arity`, a call "
        "with an argument count the declaration cannot take; `members`, a member the class and "
        "its bases do not have. Each only where it is certain.\n\n";
    out += table(
        {"Language", "Tier", "Files", "Queries", "Imports", "Tests", "Mentions", "Diagnostics"},
        rows);
    return out;
}

TEST(PluginsLanguagesDoc, MatchesTheRegistry) {
    const std::string rendered = render();
    const char* regenerate =
        std::getenv("ULSP_REGENERATE"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    if (regenerate != nullptr && std::string_view(regenerate) == "1") {
        std::ofstream(ULSP_LANGUAGES_DOC, std::ios::binary) << rendered;
    }
    const std::ifstream in(ULSP_LANGUAGES_DOC, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str(), rendered)
        << ULSP_LANGUAGES_DOC << " is stale or missing; regenerate: ULSP_REGENERATE=1 ctest "
        << "--preset dev -R plugins_languages_doc";
}

} // namespace
} // namespace ulsp
