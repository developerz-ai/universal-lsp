// Resolution goldens: every tests/analysis/fixtures/<language>/resolve/ is a
// small multi-file project; its non-`contains` edges, with provenance and
// candidate counts, must equal `_expected.edges` beside it. Regenerate with
// `bin/dev golden` and review the diff — each line is a claim about the code.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <optional>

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
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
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

/// Each file's keyword labels as `callee.parameter`, resolved together.
std::vector<std::string> keyword_bindings(const std::map<std::string, std::string>& files,
                                          const std::string& caller) {
    resolve::Resolver resolver(parse::LanguageRegistry::builtin());
    std::optional<resolve::FileId> id;
    for (const auto& [path, text] : files) {
        const auto file =
            resolver.upsert(path, resolve::in_memory(std::make_shared<const extract::FileFacts>(
                                      test::extract("python", text))));
        if (path == caller) {
            id = file;
        }
    }
    resolver.resolve([](auto, auto) {});
    std::vector<std::string> out;
    for (const auto& t : resolver.keyword_targets(id.value())) {
        const auto& there = resolver.surface(t.callee.file);
        out.push_back(std::string(there.str(there.defs.qualified_name[t.callee.def])) + "." +
                      std::string(there.str(there.params.name[t.parameter])));
    }
    return out;
}

TEST(ResolveFixtures, PythonKeywordLabelBindsOnlyANamedParameter) {
    EXPECT_EQ(keyword_bindings({{"params.py", "def f(pos, /, named, *args, only, **rest):\n"
                                              "    _ = lambda ghost=None: ghost\n"
                                              "def call():\n"
                                              "    f(1, pos=2, named=3, args=4, only=5, rest=6, "
                                              "ghost=7)\n"}},
                               "params.py"),
              (std::vector<std::string>{"f.named", "f.only"}));
}

TEST(ResolveFixtures, PythonKeywordLabelBindsAcrossFilesOnlyThroughAProvenCallee) {
    EXPECT_EQ(keyword_bindings({{"target.py", "def send(mode): pass\n"},
                                {"caller.py", "from target import send\n"
                                              "def use(): send(mode=1)\n"}},
                               "caller.py"),
              std::vector<std::string>{"send.mode"});
    EXPECT_TRUE(keyword_bindings({{"target.py", "def send(mode): pass\n"},
                                  {"caller.py", "def use(): send(mode=1)\n"}},
                                 "caller.py")
                    .empty());
}

TEST(ResolveFixtures, PythonParameterReadsNeverResolveToAModuleName) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"returns.py", "tags = 0\n"
                                  "def plain(tags):\n    return tags\n"
                                  "def typed(tags: str = 'default'):\n    return tags\n"
                                  "def call(tags):\n    plain(tags=tags)\n"
                                  "def other():\n    return tags\n"}});
    const auto edges = test::reference_edges(g);
    for (const auto* function : {"plain", "typed", "call"}) {
        EXPECT_EQ(edges.find(std::string("returns.py:") + function + " -reads"), std::string::npos)
            << edges;
    }
}

TEST(ResolveFixtures, PythonKeywordLabelOwnsOuterCall) {
    constexpr std::string_view source = "def build(tags):\n"
                                        "    def outer(tags):\n"
                                        "        return tags\n"
                                        "    def inner(tags):\n"
                                        "        return tags\n"
                                        "    outer(inner(), tags=tags)\n";
    const auto facts = test::extract("python", std::string(source));
    const auto label_at = source.find("tags=tags");
    std::uint32_t label = extract::kNone;
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.refs.range[i].bytes.begin == label_at)
            label = i;
    }
    ASSERT_NE(label, extract::kNone);
    EXPECT_EQ(facts.refs.keyword_labels, std::vector<std::uint32_t>{label});
    ASSERT_EQ(facts.refs.keyword_calls.size(), 1U);
    ASSERT_NE(facts.refs.keyword_calls.front(), extract::kNone);
    EXPECT_EQ(facts.str(facts.refs.name[facts.refs.keyword_calls.front()]), "outer");
    EXPECT_EQ(keyword_bindings({{"sample.py", std::string(source)}}, "sample.py"),
              std::vector<std::string>{"build.outer.tags"});
}

TEST(ResolveFixtures, PythonKeywordLabelsAreFoundWhateverStandsBeforeTheirSign) {
    const std::string source = "def go(a, b, c, d, e):\n"
                               "    go(a = 1, b # why\n = 2, c \\\n = 3, d\n= 4, e=a == b)\n";
    const auto facts = test::extract("python", source);
    std::vector<std::string> labels;
    for (const auto ref : facts.refs.keyword_labels) {
        labels.emplace_back(facts.str(facts.refs.name[ref]));
    }
    EXPECT_EQ(labels, (std::vector<std::string>{"a", "b", "c", "d", "e"}));
}

TEST(ResolveFixtures, PythonParametersAreNotDefinitions) {
    const auto facts = test::extract("python", "class C:\n"
                                               "    def m(self, a, /, b=1, *rest, c, **kw):\n"
                                               "        pass\n");
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        EXPECT_NE(facts.defs.kind[d], extract::DefKind::variable)
            << facts.str(facts.defs.qualified_name[d]);
    }
    std::vector<std::string> params;
    for (std::uint32_t p = 0; p < facts.params.size(); ++p) {
        params.push_back(std::string(facts.str(facts.defs.qualified_name[facts.params.owner[p]])) +
                         "." + std::string(facts.str(facts.params.name[p])) +
                         (facts.params.keyword[p] != 0 ? "=" : ""));
    }
    EXPECT_EQ(params, (std::vector<std::string>{"C.m.self", "C.m.a", "C.m.b=", "C.m.rest",
                                                "C.m.c=", "C.m.kw"}));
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
