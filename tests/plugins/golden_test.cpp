// Per-language goldens for the official plugins: every sample under
// tests/plugins/<language>/ is run through its plugin and the result — the
// outline (queries.outline), the FileFacts (tags + facts: definitions,
// references, imports, tests, routes, env vars, SQL tables) and the resolved
// edges with provenance — must equal `<sample>.golden` beside it. A plugin
// change shows up as a golden diff: regenerate with `bin/dev golden` and
// review it.
#include "analysis/extract/facts_dump.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/grammars.hpp"
#include "analysis/graph/code_graph.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/arena.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp;
using namespace ulsp::analysis;

constexpr std::string_view kGoldenSuffix = ".golden";

bool updating() {
    const char* v = std::getenv(
        "ULSP_UPDATE_GOLDEN"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    return v != nullptr && std::string_view(v) == "1";
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

const plugin::Plugin& official(std::string_view language) {
    static const std::vector<plugin::Plugin> plugins = [] {
        plugin::LoadOptions options;
        for (const Grammar& g : grammars()) {
            options.official_grammars.emplace_back(g.id);
        }
        return plugin::load_official_plugins(options);
    }();
    const auto it = std::ranges::find_if(plugins, [&](const plugin::Plugin& p) {
        return std::ranges::any_of(p.manifest.languages,
                                   [&](const plugin::LanguageSpec& l) { return l.id == language; });
    });
    if (it == plugins.end()) {
        throw core::InvariantError("plugins_golden", "no plugin serves " + std::string(language),
                                   "add plugins/" + std::string(language));
    }
    return *it;
}

// "L<line> <context...> <name...>", one per outline item, in document order.
std::string outline(const parse::Language& language, std::string_view source) {
    const auto& text = official(language.id()).manifest.query(plugin::QueryKind::outline);
    if (text.empty()) {
        return {};
    }
    const parse::CompiledQuery query(language.ts_language(), text, "outline.scm");
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = source,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::string>> items;
    (void)parse::run_query(
        query, ts_tree_root_node(tree.get()), source, {}, [&](const parse::Match& m) {
            TSNode item{};
            std::string context;
            std::string name;
            for (const auto& c : m.captures) {
                const auto capture = query.capture_name(c.id);
                const auto text_of = std::string(parse::node_text(c.node, source));
                if (capture == "item") {
                    item = c.node;
                } else if (capture == "context") {
                    context += text_of + " ";
                } else if (capture == "name") {
                    name += (name.empty() ? "" : " ") + text_of;
                }
            }
            if (!ts_node_is_null(item)) {
                items.emplace(ts_node_start_byte(item), ~ts_node_end_byte(item),
                              "L" + std::to_string(ts_node_start_point(item).row + 1) + " " +
                                  context + name);
            }
        });
    std::string out;
    for (const auto& [begin, end, line] : items) {
        out += line + '\n';
    }
    return out;
}

// Every edge but `contains` (the FileFacts dump pins structure), with provenance.
std::string edges(const std::string& path, extract::FileFacts facts) {
    graph::CodeGraph g("/ws");
    g.upsert(path,
             resolve::in_memory(std::make_shared<const extract::FileFacts>(std::move(facts))));
    g.settle();
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.find(" -contains[") == std::string::npos) {
            out += line + '\n';
        }
    }
    return out;
}

std::string render(const fs::path& file) {
    const auto source = read_file(file);
    const auto& registry = parse::LanguageRegistry::builtin();
    const auto* language = registry.detect(file.filename().string(), source.substr(0, 256));
    if (language == nullptr) {
        throw core::InvariantError("plugins_golden", "no language for " + file.string(),
                                   "name the sample with its language's extension");
    }
    const core::ArenaScope scope;
    auto facts = extract::extract_file_facts(
                     *language, source,
                     {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}})
                     .value();
    std::string out = "## outline\n" + outline(*language, source);
    out += "\n## facts\n" + extract::dump(facts, source);
    out += "\n## edges\n" + edges(file.filename().string(), std::move(facts));
    return out;
}

class PluginGolden : public ::testing::TestWithParam<std::string> {};

TEST_P(PluginGolden, MatchesGolden) {
    const fs::path dir = fs::path(ULSP_PLUGINS_FIXTURES) / GetParam();
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.is_regular_file() && !e.path().string().ends_with(kGoldenSuffix)) {
            files.push_back(e.path());
        }
    }
    std::ranges::sort(files);
    ASSERT_FALSE(files.empty()) << "no sample in " << dir;
    for (const auto& file : files) {
        const auto actual = render(file);
        const auto golden = file.string() + std::string(kGoldenSuffix);
        if (updating()) {
            std::ofstream(golden, std::ios::binary) << actual;
            continue;
        }
        ASSERT_TRUE(fs::exists(golden)) << golden << " missing; generate it with `bin/dev golden`";
        EXPECT_EQ(read_file(golden), actual)
            << file << ": plugin output changed. If intended: `bin/dev golden`, review the diff.";
    }
}

// The required set; a sample directory not listed here fails below.
const std::vector<std::string> kLanguages{
    "astro",      "bash",   "c",          "clojure", "cmake", "cpp",   "csharp",
    "css",        "dart",   "dockerfile", "elixir",  "elm",   "erb",   "erlang",
    "gdscript",   "go",     "graphql",    "haskell", "hcl",   "html",  "java",
    "javascript", "json",   "julia",      "kotlin",  "lua",   "luau",  "make",
    "markdown",   "nix",    "objc",       "ocaml",   "perl",  "php",   "powershell",
    "proto",      "python", "r",          "ruby",    "rust",  "scala", "scss",
    "solidity",   "sql",    "svelte",     "swift",   "toml",  "tsx",   "typescript",
    "vue",        "yaml",   "zig",
};

INSTANTIATE_TEST_SUITE_P(Languages, PluginGolden, ::testing::ValuesIn(kLanguages),
                         [](const auto& param_info) { return param_info.param; });

TEST(PluginGoldenSamples, EverySampleDirectoryIsTested) {
    for (const auto& e : fs::directory_iterator(ULSP_PLUGINS_FIXTURES)) {
        if (e.is_directory()) {
            EXPECT_NE(std::ranges::find(kLanguages, e.path().filename().string()), kLanguages.end())
                << e.path() << " has samples no test runs; add it to kLanguages";
        }
    }
}

} // namespace
