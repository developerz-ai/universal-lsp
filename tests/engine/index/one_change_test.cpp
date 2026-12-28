// A command that takes in one change and ends, again and again: each starts from what the one
// before it saved, and reads of it what the change comes by (indexer::SavedIndex). What it
// answers, and what it saves, has to be what an index of the same files made from nothing says.
// tests/analysis/random_saves_test.cpp holds the graph to that for more languages and edits;
// this has the cache between two edits.
#include "engine/cache/checkpoint.hpp"
#include "engine/core/log.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class SavedAnswers : public IndexFixture {
protected:
    static std::string answers(const indexer::IndexSnapshot& snap);
    std::string fresh_answers();
    static std::string difference(const std::string& got, const std::string& expected);

    void expect_reopened(const std::string& expected) {
        auto again = open();
        const auto report = again->settle();
        EXPECT_EQ(report.changed, 0U);
        EXPECT_EQ(report.apply.files_resolved, 0U);
        EXPECT_EQ(report.apply.resolutions_reused, 0U);
        EXPECT_EQ(report.apply.files_republished, 0U);
        EXPECT_TRUE(report.apply.resolution_fallback.empty());
        EXPECT_FALSE(report.apply.restored);
        EXPECT_FALSE(report.apply.materialized);
        EXPECT_EQ(again->load_report().source, indexer::LoadReport::Source::own);
        again->load_answers();
        const auto saved = answers(*again->snapshot());
        EXPECT_TRUE(saved == expected) << difference(saved, expected);
    }
};

class OneChangeTest : public SavedAnswers, public testing::WithParamInterface<std::uint32_t> {
protected:
    OneChangeTest() {
        for (int i = 0; i < 30; ++i) {
            spit(repo() / module_path(i), module(i));
        }
        for (int i = 0; i < 6; ++i) {
            for (const auto& files : {by_package(i), by_agreement(i)}) {
                for (const auto& [path, text] : files) {
                    spit(repo() / path, text);
                }
            }
        }
        spit(repo() / "config/application.rb",
             "module Shop\n  class Application\n    config.autoload_paths << 'extras'\n  end\n"
             "end\n");
        spit(
            repo() / "py/conftest.py",
            "import pytest\n\n\n@pytest.fixture(name=\"own1\")\ndef make_one():\n    return 1\n\n\n"
            "@pytest.fixture(autouse=True)\ndef clean(): ...\n\n\n@pytest.fixture\n"
            "def own2(own1): ...\n");
        clock_.pass(std::chrono::hours{1});
    }

    static std::string module_path(int i) {
        return "gen/m" + std::to_string(i % 5) + "/mod" + std::to_string(i) + ".ts";
    }

    /// Exports a function of its own and one that others have too, uses its neighbours'.
    static std::string module(int i) {
        const std::string n = std::to_string(i);
        const int to = (i + 1) % 30;
        return "import { own" + std::to_string(to) + " } from '../m" + std::to_string(to % 5) +
               "/mod" + std::to_string(to) + "';\n\nexport function own" + n +
               "(x: number): number {\n  return own" + std::to_string(to) + "(x) + shared" +
               std::to_string(i % 4) + "(x);\n}\n\nexport function shared" + std::to_string(i % 3) +
               "(x: number): number {\n  return x;\n}\n\nexport class Box" + n +
               " {\n  value = 0;\n  read(other: any) {\n    return other.read(this.value);\n  "
               "}\n}\n";
    }

    /// Files of languages that see each other by package, namespace, class or `import *`.
    static std::map<std::string, std::string> by_package(int i) {
        const std::string n = std::to_string(i);
        const std::string next = std::to_string((i + 1) % 6);
        const std::string here = std::to_string(i % 2);
        const std::string there = std::to_string((i + 1) % 2);
        return {{"java/p" + here + "/J" + n + ".java",
                 "package p" + here + ";\n\nimport p" + there + ".*;\n\npublic class J" + n +
                     " {\n  int own" + n + "(J" + next + " other) {\n    return other.own" + next +
                     "(null);\n  }\n}\n"},
                {"cs/C" + n + ".cs", "using N" + there + ";\n\nnamespace N" + here +
                                         ";\n\npublic class C" + n + "\n{\n    public int own" + n +
                                         "(C" + next + " other)\n    {\n        return " +
                                         "other.own" + next + "(null);\n    }\n}\n"},
                {"go/q" + here + "/g" + n + ".go", "package q" + here + "\n\nfunc own" + n +
                                                       "() int {\n\treturn own" +
                                                       std::to_string((i + 2) % 6) + "()\n}\n"},
                {"py/mod" + n + ".py", "from py.mod" + next + " import *\n\n\ndef own" + n +
                                           "(x):\n    return own" + next + "(x)\n"},
                {"rb/r" + n + ".rb",
                 "class Box\n  def own" + n + "\n    own" + next + "\n  end\nend\n"}};
    }

    /// Files that are joined by what neither names in the other: an autoloader's roots, what a
    /// test framework hands on, the class of a file of another language, a module that is handed on
    /// whole. And names that none has but its own file: a method of an example group, a test's
    /// title, a program in a string.
    static std::map<std::string, std::string> by_agreement(int i) {
        const std::string n = std::to_string(i);
        const std::string next = std::to_string((i + 1) % 6);
        const std::string here = std::to_string(i % 2);
        const std::string module =
            "'../" + module_path(i).substr(0, module_path(i).size() - 3) + "'";
        return {
            {"web/whole" + n + ".ts", "export * as api" + n + " from " + module +
                                          ";\nexport const held" + n + " = await import(" + module +
                                          ");\n"},
            {"web/use" + n + ".ts", "import { api" + n + ", held" + n + " } from './whole" + n +
                                        "';\napi" + n + ".own" + n + "(1);\nheld" + n + ".own" + n +
                                        "(2);\nnew held" + n + ".Box" + n + "().read(3);\n"},
            {"extras/shelf" + n + ".rb", "class Shelf" + n + "\n  def own" + n + "\n    Shelf" +
                                             next + ".new.own" + next + "\n  end\nend\n"},
            {"lib/shelves" + n + ".rb", "module Other\n  class Shelf" + n + "\n    def own" + next +
                                            "\n    end\n  end\nend\n"},
            {"spec/r" + n + "_spec.rb",
             "describe 'own" + n + "' do\n  let(:own" + n + ") { Shelf" + n + ".new }\n  it 'own" +
                 next + "' do\n    own" + n + ".own" + n + "\n    own" + next +
                 "\n    run(<<~RUBY)\n      class Shelf" + n + "\n        def own" + next +
                 "\n        end\n      end\n    RUBY\n  end\nend\n"},
            {"py/test_mod" + n + ".py",
             "def test_own" + n + "(own" + n + ", own" + next + "):\n    own" + n + "\n"},
            {"java/p" + here + "/K" + n + ".kt", "package p" + here + "\n\nfun own" + n +
                                                     "(): Int { return 1 }\n\nclass K" + n +
                                                     " {\n    val size: Int = own" + n + "()\n}\n"},
            {"java/p" + here + "/U" + n + ".java",
             "package p" + here + ";\n\nclass U" + n + " {\n  int own(K" + n +
                 " k) {\n    return K" + n + "Kt.own" + n + "() + k.getSize();\n  }\n}\n"}};
    }

    std::vector<std::string> sources() const {
        std::vector<std::string> out;
        for (const auto& entry : fs::recursive_directory_iterator(repo())) {
            if (entry.is_regular_file()) {
                out.push_back(fs::relative(entry.path(), repo()).generic_string());
            }
        }
        std::ranges::sort(out);
        return out;
    }
};

/// Every edge with the lines it joins and all it says of itself, every definition.
std::string SavedAnswers::answers(const indexer::IndexSnapshot& snap) {
    std::vector<std::string> lines;
    const auto& g = snap.graph();
    const auto place = [&](std::uint32_t node) {
        const auto v = indexer::view(snap, node);
        return v.path + ":" + std::to_string(v.line) + ":" + v.name;
    };
    for (std::uint32_t n = 0; n < g.size(); ++n) {
        if (!g.live(n)) {
            continue;
        }
        for (const auto& e : g.out(n)) {
            lines.push_back(place(n) + " -" + std::string(analysis::graph::to_string(e.kind)) +
                            "/" + std::to_string(static_cast<int>(e.provenance)) + "/" +
                            std::to_string(e.candidates) + "-> " + place(e.node));
        }
    }
    std::ranges::sort(lines);
    std::string out;
    for (const auto& line : lines) {
        out += line + "\n";
    }
    return out + symbols(snap);
}

std::string SavedAnswers::fresh_answers() {
    // The oracle only reads its in-memory answers; nothing reopens it.
    auto fresh = options();
    fresh.cache_dir.reset();
    return answers(*open(std::move(fresh))->settle().snapshot);
}

/// The first line where two answers differ, from both.
std::string SavedAnswers::difference(const std::string& got, const std::string& expected) {
    std::istringstream a(got);
    std::istringstream b(expected);
    std::string one;
    std::string other;
    while (true) {
        const bool more = static_cast<bool>(std::getline(a, one));
        const bool too = static_cast<bool>(std::getline(b, other));
        if (!more && !too) {
            return "none";
        }
        if (one != other || more != too) {
            return "got      " + one + "\nexpected " + other;
        }
    }
}

/// Edits of files on disk, each of a kind an editor or an agent makes.
class Edits {
public:
    explicit Edits(std::uint32_t seed) : random_(seed) {}

    std::string one(const fs::path& repo, const std::vector<std::string>& files) {
        const std::string path = files[below(files.size())];
        const std::string n = std::to_string(++made_);
        const std::string text = slurp(repo / path);
        switch (below(7)) {
        case 0: {
            const std::string added = "gen/m" + std::to_string(below(5)) + "/new" + n + ".ts";
            spit(repo / added, "import { own3 } from '../m3/mod3';\nexport function own" +
                                   std::to_string(below(40)) + "() {\n  return own3(1) + added" +
                                   std::to_string(below(6)) + "();\n}\nexport function added" +
                                   std::to_string(below(6)) + "() {}\n");
            return "add " + added;
        }
        case 1:
            fs::remove(repo / path);
            return "delete " + path;
        case 2: {
            const auto to =
                fs::path(path).parent_path() / ("moved" + n + fs::path(path).extension().string());
            fs::rename(repo / path, repo / to);
            return "rename " + path + " to " + to.generic_string();
        }
        case 3: // a line in front: every row and range below it moves
            spit(repo / path, "\n" + text);
            return "shift " + path;
        case 4: {
            const std::string one = "own" + std::to_string(below(30));
            const std::string other = "own" + std::to_string(below(40));
            std::string changed = text;
            for (auto at = changed.find(one); at != std::string::npos;
                 at = changed.find(one, at + other.size())) {
                changed.replace(at, one.size(), other);
            }
            spit(repo / path, changed + "\n");
            return "call " + one + " " + other + " in " + path;
        }
        case 5: {
            const auto at = text.empty() ? 0 : text.find('\n', below(text.size()));
            const auto end = at == std::string::npos ? at : text.find('\n', at + 1);
            spit(repo / path,
                 end == std::string::npos ? text + "\n" : text.substr(0, at) + text.substr(end));
            return "delete a line of " + path;
        }
        default:
            spit(repo / path, text + "\nexport function shared" + std::to_string(below(4)) +
                                  "() { return own" + std::to_string(below(30)) + "(2); }\n");
            return "append to " + path;
        }
    }

    std::size_t below(std::size_t n) { return random_() % n; }

private:
    std::mt19937 random_; // NOLINT(cert-msc32-c,cert-msc51-cpp): the same every run
    int made_ = 0;
};

TEST_P(OneChangeTest, EveryStartFromTheLastOneAnswersAsIfItWereTheFirst) {
    open()->settle(); // saved as it closes
    Edits edits(GetParam());
    for (int round = 0; round < 24; ++round) {
        std::string what = "round " + std::to_string(round) + ": " + edits.one(repo(), sources());
        for (std::size_t more = edits.below(8); more >= 6; --more) {
            what += ", " + edits.one(repo(), sources());
        }
        const auto report = open()->settle();
        ASSERT_FALSE(report.apply.materialized) << what;
        ASSERT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
        const auto expected = fresh_answers();
        const auto got = answers(*report.snapshot);
        ASSERT_EQ(got.size(), expected.size()) << what << "\n" << difference(got, expected);
        ASSERT_TRUE(got == expected) << what << "\n" << difference(got, expected);
        SCOPED_TRACE(what);
        expect_reopened(expected);
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, OneChangeTest, testing::Values(1U, 2U, 3U, 4U, 5U));

class ApplyWorkTest : public SavedAnswers, public testing::WithParamInterface<bool> {};

TEST(ApplyWork, AggregationKeepsFinalReuseAndFirstFallback) {
    indexer::ApplyStats work;
    work.upserted = 1;
    work.restored = true;
    work.files_resolved = 2;
    work.resolutions_reused = 8;
    work.files_republished = 2;

    indexer::ApplyStats edit;
    edit.upserted = 1;
    edit.files_resolved = 1;
    edit.resolutions_reused = 7;
    edit.files_republished = 1;
    work += std::move(edit);
    work += indexer::ApplyStats{}; // late scan with nothing to integrate
    EXPECT_EQ(work.resolutions_reused, 7U);
    EXPECT_EQ(work.files_resolved, 3U);
    EXPECT_EQ(work.files_republished, 3U);

    indexer::ApplyStats fallback;
    fallback.materialized = true;
    fallback.files_resolved = 10;
    fallback.files_republished = 10;
    fallback.resolution_fallback = "the saved resolution could not be read";
    work += std::move(fallback);
    work += indexer::ApplyStats{};
    EXPECT_EQ(work.resolutions_reused, 0U);
    EXPECT_EQ(work.files_resolved, 13U);
    EXPECT_EQ(work.files_republished, 13U);
    EXPECT_TRUE(work.restored);
    EXPECT_TRUE(work.materialized);
    EXPECT_EQ(work.resolution_fallback, "the saved resolution could not be read");
}

TEST_P(ApplyWorkTest, AResolutionFallbackAddsTheRebuildToTheEditWork) {
    const bool damaged = GetParam();
    const auto cold = open()->settle(); // checkpoint on close
    EXPECT_EQ(cold.apply.resolutions_reused, 0U);
    EXPECT_TRUE(cold.apply.resolution_fallback.empty());
    std::size_t sources = 0;
    std::size_t records = 0;
    {
        auto loaded = cache::load_checkpoint(cache(), {});
        ASSERT_TRUE(loaded.resolutions);
        sources = loaded.resolutions()->files();
        records = loaded.state.records.size();
        if (damaged) {
            // Write a checksummed checkpoint with only the RESOLVE payload invalid.
            loaded.state.resolutions = "invalid cold block";
            loaded.state.keep_search = true;
            cache::write_checkpoint(cache(), std::move(loaded.state), {});
        }
    }

    const auto path = repo() / "src/config.ts";
    auto text = slurp(path);
    const std::string name = "parseConfig";
    const auto at = text.find(name);
    ASSERT_NE(at, std::string::npos);
    text.replace(at, name.size(), "readConfig");
    spit(path, text);

    auto warm = open();
    const auto report = warm->settle();
    ASSERT_EQ(report.changed, 1U);
    EXPECT_EQ(report.apply.restored, !damaged);
    EXPECT_EQ(report.apply.materialized, damaged);
    // config.ts, main.ts and the config test. None of the other sources is affected.
    constexpr std::size_t closure = 3;
    ASSERT_GT(sources, closure);
    EXPECT_EQ(report.apply.files_resolved, closure + (damaged ? sources : 0U));
    EXPECT_EQ(report.apply.resolutions_reused, damaged ? 0U : sources - closure);
    EXPECT_EQ(report.apply.files_republished, closure + (damaged ? records : 0U));
    if (damaged) {
        ASSERT_EQ(report.apply.problems.size(), 1U);
        EXPECT_NE(report.apply.problems.front().what.find("unknown cache block tag"),
                  std::string::npos);
        EXPECT_EQ(report.apply.resolution_fallback, report.apply.problems.front().what);
    } else {
        EXPECT_TRUE(report.apply.problems.empty());
        EXPECT_TRUE(report.apply.resolution_fallback.empty());
    }
    const auto expected = fresh_answers();
    const auto got = answers(*report.snapshot);
    EXPECT_TRUE(got == expected) << difference(got, expected);
    const auto idle = warm->settle();
    EXPECT_EQ(idle.changed, 0U);
    EXPECT_EQ(idle.apply.files_resolved, 0U);
    EXPECT_EQ(idle.apply.resolutions_reused, 0U);
    EXPECT_EQ(idle.apply.files_republished, 0U);
    EXPECT_FALSE(idle.apply.restored);
    EXPECT_FALSE(idle.apply.materialized);
    EXPECT_TRUE(idle.apply.resolution_fallback.empty());
    ASSERT_TRUE(warm->checkpoint().has_value());
    warm.reset();
    expect_reopened(expected);
}

TEST_P(ApplyWorkTest, PrepareExplainsMaterializationWhenSavedResolutionsAreMissing) {
    const bool missing = GetParam();
    open()->settle(); // checkpoint on close
    {
        auto loaded = cache::load_checkpoint(cache(), {});
        ASSERT_TRUE(loaded.resolutions);
        ASSERT_FALSE(loaded.state.records.empty());
        if (missing) {
            loaded.state.keep_resolutions = false;
            loaded.state.resolutions.clear();
            loaded.state.keep_search = true;
            cache::write_checkpoint(cache(), std::move(loaded.state), {});
            const auto rewritten = cache::load_checkpoint(cache(), {});
            ASSERT_FALSE(rewritten.resolutions);
            ASSERT_TRUE(rewritten.state.model);
            ASSERT_FALSE(rewritten.state.records.empty());
        }
    }

    const auto file = scratch_.path() / "prepare.log";
    core::Logger log(core::LogConfig{.file = file}, clock_);
    auto opts = options();
    opts.log = &log;
    auto warm = open(std::move(opts));
    ASSERT_EQ(warm->load_report().source, indexer::LoadReport::Source::own);
    warm->prepare_live().get();

    const auto logged = slurp(file);
    const auto at = logged.find("index prepare: ");
    ASSERT_NE(at, std::string::npos) << logged;
    const auto line = logged.substr(at, logged.find('\n', at) - at);
    EXPECT_TRUE(line.starts_with(missing ? "index prepare: restored=false materialized=true "
                                         : "index prepare: restored=true materialized=false "))
        << line;
    if (missing) {
        EXPECT_NE(line.find("; resolution_fallback=no saved resolutions for the adopted index"),
                  std::string::npos)
            << line;
    } else {
        EXPECT_EQ(line.find("resolution_fallback="), std::string::npos) << line;
    }
    EXPECT_EQ(logged.find("preparing the committer failed:"), std::string::npos) << logged;
    EXPECT_EQ(logged.find("index apply:"), std::string::npos) << logged;
    const auto expected = fresh_answers();
    const auto got = answers(*warm->snapshot());
    EXPECT_TRUE(got == expected) << difference(got, expected);
}

INSTANTIATE_TEST_SUITE_P(Cache, ApplyWorkTest, testing::Bool());

} // namespace
} // namespace ulsp::test
