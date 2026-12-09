// Resolution goldens: every tests/analysis/fixtures/<language>/resolve/ is a
// small multi-file project; its non-`contains` edges, with provenance and
// candidate counts, must equal `_expected.edges` beside it. Regenerate with
// `bin/dev golden` and review the diff — each line is a claim about the code.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::analysis;

bool updating() {
    const char* v = std::getenv(
        "ULSP_UPDATE_GOLDEN"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    return v != nullptr && std::string_view(v) == "1";
}

class ResolveGolden : public ::testing::TestWithParam<std::string> {};

TEST_P(ResolveGolden, MatchesExpectedEdges) {
    const fs::path dir = fs::path(ULSP_ANALYSIS_FIXTURES) / GetParam() / "resolve";
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, test::read_tree(dir));
    const auto actual = test::reference_edges(g);
    const auto golden = (dir / "_expected.edges").string();
    if (updating()) {
        std::ofstream(golden, std::ios::binary) << actual;
        return;
    }
    ASSERT_TRUE(fs::exists(golden)) << golden << " missing; generate it with `bin/dev golden`";
    EXPECT_EQ(test::read_file(golden), actual)
        << GetParam()
        << ": resolved edges changed. If intended: `bin/dev golden`, review the diff.";
}

TEST(ResolveFixtures, PythonKeywordLabelResolvesOnlyToANamedParameter) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, {{"params.py", "def f(pos, /, named, *args, only, **rest):\n"
                                 "    _ = lambda ghost=None: ghost\n"
                                 "def call():\n"
                                 "    f(1, pos=2, named=3, args=4, only=5, rest=6, ghost=7)\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("params.py:call -reads[resolved]-> params.py:f.named"), std::string::npos)
        << edges;
    EXPECT_NE(edges.find("params.py:call -reads[resolved]-> params.py:f.only"), std::string::npos)
        << edges;
    for (const auto* name : {"pos", "args", "rest", "ghost"}) {
        EXPECT_EQ(edges.find(std::string("params.py:call -reads[resolved]-> params.py:f.") + name),
                  std::string::npos)
            << edges;
    }
}

TEST(ResolveFixtures, PythonKeywordLabelDoesNotProveANameOnlyCallee) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g, {{"target.py", "def send(mode): pass\n"}, {"caller.py", "def use(): send(mode=1)\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("caller.py:use -reads[heuristic]-> target.py:send.mode"),
              std::string::npos)
        << edges;
}

TEST(ResolveFixtures, PythonBareReturnsReadParametersOfTheirOwnFunction) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, {{"returns.py", "external = 1\n"
                                  "def plain(tags):\n    return tags\n"
                                  "def typed(tags: str = 'default'):\n    return tags\n"
                                  "def other(tags):\n    return external\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("returns.py:plain -reads[resolved]-> returns.py:plain.tags"),
              std::string::npos)
        << edges;
    EXPECT_NE(edges.find("returns.py:typed -reads[resolved]-> returns.py:typed.tags"),
              std::string::npos)
        << edges;
    EXPECT_EQ(edges.find("returns.py:other -reads"), std::string::npos) << edges;
}

TEST(ResolveFixtures, PythonKeywordLabelOwnsOuterCall) {
    constexpr std::string_view source = "def build(tags):\n"
                                        "    def outer(tags):\n"
                                        "        return tags\n"
                                        "    def inner(tags):\n"
                                        "        return tags\n"
                                        "    outer(inner(), tags=tags)\n";
    auto facts =
        std::make_shared<const extract::FileFacts>(test::extract("python", std::string(source)));
    const auto label_at = source.find("tags=tags");
    const auto value_at = label_at + 5;
    std::uint32_t label = extract::kNone;
    std::uint32_t value = extract::kNone;
    for (std::uint32_t i = 0; i < facts->refs.size(); ++i) {
        if (facts->refs.range[i].bytes.begin == label_at)
            label = i;
        if (facts->refs.range[i].bytes.begin == value_at)
            value = i;
    }
    ASSERT_NE(label, extract::kNone);
    ASSERT_NE(value, extract::kNone);
    EXPECT_EQ(facts->refs.keyword_labels, std::vector<std::uint32_t>{label});
    ASSERT_EQ(facts->refs.keyword_calls.size(), 1U);
    ASSERT_NE(facts->refs.keyword_calls.front(), extract::kNone);
    EXPECT_EQ(facts->str(facts->refs.name[facts->refs.keyword_calls.front()]), "outer");
    resolve::Resolver resolver;
    const auto file = resolver.upsert("sample.py", resolve::in_memory(facts));
    const auto caller = facts->refs.enclosing[label];
    std::vector<std::string> reads;
    resolver.resolve([&](resolve::FileId owner, std::span<const resolve::ResolvedEdge> edges) {
        EXPECT_EQ(owner, file);
        for (const auto& edge : edges) {
            if (edge.kind == graph::EdgeKind::reads && edge.to.file == file &&
                edge.from_def == caller) {
                reads.emplace_back(facts->str(facts->defs.qualified_name[edge.to.def]));
            }
        }
    });
    EXPECT_NE(std::ranges::find(reads, "build.outer.tags"), reads.end());
    EXPECT_NE(std::ranges::find(reads, "build.tags"), reads.end());
    EXPECT_EQ(std::ranges::find(reads, "build.inner.tags"), reads.end());

    // Resolve each span separately: edges deliberately deduplicate locations.
    const auto targets_with_other_span_renamed = [&](std::size_t other) {
        std::string edited(source);
        edited.replace(other, 4, "lost");
        auto isolated = std::make_shared<const extract::FileFacts>(test::extract("python", edited));
        resolve::Resolver only;
        const auto id = only.upsert("sample.py", resolve::in_memory(isolated));
        std::vector<std::string> targets;
        only.resolve([&](resolve::FileId owner, std::span<const resolve::ResolvedEdge> edges) {
            EXPECT_EQ(owner, id);
            for (const auto& edge : edges) {
                if (edge.kind == graph::EdgeKind::reads && edge.to.file == id &&
                    edge.from_def == caller) {
                    targets.emplace_back(isolated->str(isolated->defs.qualified_name[edge.to.def]));
                }
            }
        });
        return targets;
    };
    const auto label_targets = targets_with_other_span_renamed(value_at);
    EXPECT_NE(std::ranges::find(label_targets, "build.outer.tags"), label_targets.end());
    EXPECT_EQ(std::ranges::find(label_targets, "build.tags"), label_targets.end());
    const auto value_targets = targets_with_other_span_renamed(label_at);
    EXPECT_NE(std::ranges::find(value_targets, "build.tags"), value_targets.end());
    EXPECT_EQ(std::ranges::find(value_targets, "build.outer.tags"), value_targets.end());
}

const std::vector<std::string> kLanguages{"c",      "cpp",        "csharp", "elixir", "go",
                                          "java",   "javascript", "kotlin", "lua",    "php",
                                          "python", "ruby",       "rust",   "swift",  "typescript"};

INSTANTIATE_TEST_SUITE_P(Languages, ResolveGolden, ::testing::ValuesIn(kLanguages),
                         [](const auto& param_info) { return param_info.param; });

TEST(ResolveFixtures, EveryResolveProjectIsTested) {
    for (const auto& entry : fs::directory_iterator(ULSP_ANALYSIS_FIXTURES)) {
        if (fs::is_directory(entry.path() / "resolve")) {
            EXPECT_NE(std::ranges::find(kLanguages, entry.path().filename().string()),
                      kLanguages.end())
                << entry.path() << "/resolve has a project no test runs; add it to kLanguages";
        }
    }
}

} // namespace
