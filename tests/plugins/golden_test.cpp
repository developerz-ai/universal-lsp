// Per-language goldens for the official plugins: every sample under
// tests/plugins/<language>/ is run through its plugin and the result — the
// outline (queries.outline), the FileFacts (tags + facts: definitions,
// references, imports, tests, routes, env vars, SQL tables) and the resolved
// edges with provenance — must equal `<sample>.golden` beside it. A plugin
// change shows up as a golden diff: regenerate with `bin/dev golden` and
// review it.
//
// Two optional goldens pin what those sections do not: `<sample>.scopes.golden`
// (the lexical scope tree of queries.locals and what each binding reaches) and
// `<sample>.highlights.golden` (the style the editor gives each token). One is
// checked when it exists: create it empty and regenerate. The languages in
// kDeepLanguages must have both for every sample.
#include "analysis/extract/facts_dump.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/grammars.hpp"
#include "analysis/graph/code_graph.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/arena.hpp"
#include "engine/lsp/highlight.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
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
constexpr std::string_view kScopesSuffix = ".scopes.golden";
constexpr std::string_view kHighlightsSuffix = ".highlights.golden";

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
    // `#is? local` in an outline reads the plugin's own locals query.
    const TSNode root = ts_tree_root_node(tree.get());
    const auto& locals_text = official(language.id()).manifest.query(plugin::QueryKind::locals);
    std::optional<parse::CompiledQuery> locals_query;
    std::optional<parse::LocalsIndex> locals;
    if (!locals_text.empty()) {
        parse::RunResult built;
        locals_query.emplace(language.ts_language(), locals_text, "locals.scm");
        locals.emplace(parse::LocalsIndex::build(*locals_query, root, source, {}, built));
    }
    parse::RunOptions options;
    options.locals = locals ? &*locals : nullptr;
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::string>> items;
    (void)parse::run_query(query, root, source, options, [&](const parse::Match& m) {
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
                          "L" + std::to_string(ts_node_start_point(item).row + 1) + " " + context +
                              name);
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
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), "/ws");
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
    const auto* language = registry.detect(file.filename().string(), source);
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

struct ParsedSample {
    std::string source;
    const parse::Language* language;
    parse::TreeHandle tree;
};

ParsedSample parse_sample(const fs::path& file) {
    auto source = read_file(file);
    const auto* language =
        parse::LanguageRegistry::builtin().detect(file.filename().string(), source);
    if (language == nullptr) {
        throw core::InvariantError("plugins_golden", "no language for " + file.string(),
                                   "name the sample with its language's extension");
    }
    auto tree = parse::parse({.language = language->ts_language(),
                              .bytes = source,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .value();
    return {.source = std::move(source), .language = language, .tree = std::move(tree)};
}

std::string position(TSPoint p) {
    return std::to_string(p.row + 1) + ":" + std::to_string(p.column + 1);
}

const std::string& required_query(const parse::Language& language, plugin::QueryKind kind) {
    const auto& text = official(language.id()).manifest.query(kind);
    if (text.empty()) {
        throw core::InvariantError(
            "plugins_golden", std::string(language.id()) + " has a golden for a query it lacks",
            "ship the query, or delete the golden");
    }
    return text;
}

// The scope tree LocalsIndex builds from queries.locals: each scope's node type
// (of its first and last node when it spans several) and lines, the names it has
// and the references the index sends to each.
std::string scopes(const fs::path& file) {
    const auto sample = parse_sample(file);
    const parse::CompiledQuery query(sample.language->ts_language(),
                                     required_query(*sample.language, plugin::QueryKind::locals),
                                     "locals.scm");
    const TSNode root = ts_tree_root_node(sample.tree.get());
    parse::RunResult result;
    const auto index = parse::LocalsIndex::build(query, root, sample.source, {}, result);
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::string> types;
    std::map<std::uint32_t, TSPoint> points;               // of the offsets printed below
    std::map<std::uint32_t, std::set<std::uint32_t>> uses; // definition -> references
    (void)parse::run_query(query, root, sample.source, {}, [&](const parse::Match& m) {
        TSNode from{};
        for (const auto& c : m.captures) {
            const auto capture = query.capture_name(c.id);
            const auto begin = ts_node_start_byte(c.node);
            const auto end = ts_node_end_byte(c.node);
            points.emplace(begin, ts_node_start_point(c.node));
            points.emplace(end, ts_node_end_point(c.node));
            if (capture == "local.scope.from") {
                from = c.node;
            } else if (capture == "local.scope.to") {
                types.emplace(std::pair(ts_node_start_byte(from), end),
                              std::string(ts_node_type(from)) + ".." + ts_node_type(c.node));
            } else if (capture.starts_with("local.scope")) {
                types.emplace(std::pair(begin, end), ts_node_type(c.node));
            } else if (capture == "local.reference") {
                const auto site = index.definition_site(c.node, sample.source, {});
                if (site && site->position != begin) {
                    uses[site->position].insert(begin);
                }
            }
        }
    });
    // Scopes and the names they have, in document order under their scope.
    const auto all = index.scopes();
    std::vector<std::map<std::pair<std::uint32_t, std::uint32_t>, std::string>> inside(all.size());
    for (const auto& d : index.definitions()) {
        auto line = "bind " + std::string(d.name) + " @" + position(points.at(d.position));
        if (const auto it = uses.find(d.position); it != uses.end()) {
            line += " <-";
            for (const auto use : it->second) {
                line += " " + position(points.at(use));
            }
        }
        inside[d.scope].insert({{d.position, 0}, line + '\n'});
    }
    const auto indented = [](const std::string& text) {
        std::string out;
        for (std::size_t at = 0; at < text.size();) {
            const auto end = text.find('\n', at) + 1;
            out += "  " + text.substr(at, end - at);
            at = end;
        }
        return out;
    };
    const auto text_of = [&](std::uint32_t scope) {
        std::string out;
        for (const auto& [at, text] : inside[scope]) {
            out += text;
        }
        return out;
    };
    for (auto i = static_cast<std::uint32_t>(all.size()) - 1; i > 0; --i) { // children first
        const auto& s = all[i];
        inside[s.parent].insert({{s.begin, i},
                                 types.at({s.begin, s.end}) + " " + position(points.at(s.begin)) +
                                     "-" + position(points.at(s.end)) + '\n' +
                                     indented(text_of(i))});
    }
    return text_of(0);
}

// One line per token, as the editor colours it: lsp::highlight itself.
std::string highlights(const fs::path& file) {
    const auto sample = parse_sample(file);
    const auto place = [&](std::uint32_t offset) {
        const auto before = std::string_view(sample.source).substr(0, offset);
        const auto line_start = before.rfind('\n') + 1; // npos + 1 is 0
        return std::to_string(std::ranges::count(before, '\n') + 1) + ":" +
               std::to_string(offset - line_start + 1);
    };
    std::string out;
    for (const auto& h : lsp::highlight({.language = sample.language,
                                         .registry = &parse::LanguageRegistry::builtin(),
                                         .root = ts_tree_root_node(sample.tree.get()),
                                         .source = sample.source,
                                         .stop = {}})) {
        const auto text = sample.source.substr(h.begin, h.end - h.begin);
        out += place(h.begin) + "-" + place(h.end) + " " + std::string(lsp::style_name(h.style)) +
               " " + text.substr(0, text.find('\n')) + '\n';
    }
    return out;
}

// The languages at T2 by the slice-18 checklist: no sample without the two
// optional goldens.
const std::vector<std::string> kDeepLanguages{"csharp", "elixir", "java", "kotlin", "php", "swift"};

void check_golden(const fs::path& golden, const std::string& actual) {
    if (updating()) {
        std::ofstream(golden, std::ios::binary) << actual;
        return;
    }
    ASSERT_TRUE(fs::exists(golden)) << golden << " missing; generate it with `bin/dev golden`";
    EXPECT_EQ(read_file(golden), actual)
        << golden << ": plugin output changed. If intended: `bin/dev golden`, review the diff.";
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
    const bool deep = std::ranges::find(kDeepLanguages, GetParam()) != kDeepLanguages.end();
    for (const auto& file : files) {
        check_golden(file.string() + std::string(kGoldenSuffix), render(file));
        const auto scope_golden = file.string() + std::string(kScopesSuffix);
        if (deep || fs::exists(scope_golden)) {
            check_golden(scope_golden, scopes(file));
        }
        const auto highlight_golden = file.string() + std::string(kHighlightsSuffix);
        if (deep || fs::exists(highlight_golden)) {
            check_golden(highlight_golden, highlights(file));
        }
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

// Every sample, embedded languages included (ERB, Vue, Svelte, HTML, Markdown).
TEST_P(PluginGolden, HighlightsNeverOverlap) {
    for (const auto& e : fs::directory_iterator(fs::path(ULSP_PLUGINS_FIXTURES) / GetParam())) {
        if (!e.is_regular_file() || e.path().string().ends_with(kGoldenSuffix)) {
            continue;
        }
        const auto sample = parse_sample(e.path());
        std::uint32_t covered = 0;
        for (const auto& h : lsp::highlight({.language = sample.language,
                                             .registry = &parse::LanguageRegistry::builtin(),
                                             .root = ts_tree_root_node(sample.tree.get()),
                                             .source = sample.source,
                                             .stop = {}})) {
            ASSERT_LE(covered, h.begin) << e.path() << ": overlaps the token before it";
            ASSERT_LT(h.begin, h.end) << e.path();
            covered = h.end;
        }
        EXPECT_LE(covered, sample.source.size()) << e.path();
        EXPECT_GT(covered, 0U) << e.path() << " has no highlight at all";
    }
}

TEST(PluginGoldenSamples, EverySampleDirectoryIsTested) {
    for (const auto& e : fs::directory_iterator(ULSP_PLUGINS_FIXTURES)) {
        if (e.is_directory()) {
            EXPECT_NE(std::ranges::find(kLanguages, e.path().filename().string()), kLanguages.end())
                << e.path() << " has samples no test runs; add it to kLanguages";
        }
    }
}

} // namespace
