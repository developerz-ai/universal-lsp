// A command that takes in one change and ends, again and again: each starts from what the one
// before it saved, and reads of it what the change comes by (indexer::SavedIndex). What it
// answers, and what it saves, has to be what an index of the same files made from nothing says.
// tests/analysis/random_saves_test.cpp holds the graph to that for more languages and edits;
// this has the cache between two edits.
#include "engine/core/hash.hpp"
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class OneChangeFixture : public IndexFixture {
protected:
    OneChangeFixture() {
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
                 " k) {\n    return K" + n + "Kt.own" + n + "() + k.getSize();\n  }\n}\n"},
            // Code that is shown, and a method that a block gives a class with no name.
            {"docs/guide" + n + ".md",
             "# Guide\n\n```go\npackage q" + here + "\n\nfunc own" + n +
                 "() int { return 1 }\n```\n\n```kotlin\npackage p" + here + "\n\nfun K" + n +
                 ".own" + next + "(): Int { return 1 }\n```\n\n```c\n#include <own.h>\nint own" +
                 n + "(void) { return 1; }\n```\n"},
            {"rb/stub" + n + ".rb",
             "Class.new(Box) do\n  def own" + n + "\n    own" + next + "\n  end\nend\n"}};
    }

    /// Every edge with the lines it joins and all it says of itself, every definition.
    static std::string answers(const indexer::IndexSnapshot& snap) {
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

    std::string fresh_answers() {
        // The oracle only reads its in-memory answers; nothing reopens it.
        auto fresh = options();
        fresh.cache_dir.reset();
        return answers(*open(std::move(fresh))->settle().snapshot);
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

    /// The first line where two answers differ, from both.
    static std::string difference(const std::string& got, const std::string& expected) {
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
};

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

class OneChangeTest : public OneChangeFixture, public testing::WithParamInterface<std::uint32_t> {};

using CheckpointWindow = std::tuple<std::uint32_t, int>;
using CheckpointParams = testing::WithParamInterface<CheckpointWindow>;

class CheckpointChain : public OneChangeFixture, public CheckpointParams {};

constexpr int window = 8;

TEST_P(CheckpointChain, EveryStartFromTheLastOneAnswersAsIfItWereTheFirst) {
    const auto [seed, start] = GetParam();
    open()->settle(); // saved as it closes
    Edits edits(seed);
    for (int round = 0; round < start + window; ++round) {
        std::string what = "round " + std::to_string(round) + ": " + edits.one(repo(), sources());
        for (std::size_t more = edits.below(8); more >= 6; --more) {
            what += ", " + edits.one(repo(), sources());
        }
        const auto report = open()->settle();
        ASSERT_FALSE(report.apply.materialized) << what << "\n" << report.apply.resolved_anew;
        ASSERT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
        // Rebuild the same checkpoint chain up to this window. The preceding windows check
        // the prefix against the fresh and reloaded answers, so don't repeat those comparisons.
        if (round < start) {
            continue;
        }
        const auto expected = fresh_answers();
        const auto got = answers(*report.snapshot);
        ASSERT_EQ(got.size(), expected.size()) << what << "\n" << difference(got, expected);
        ASSERT_TRUE(got == expected) << what << "\n" << difference(got, expected);
        const auto again = open(); // with nothing to do, what the one before it wrote
        again->settle();
        again->load_answers();
        const auto saved = answers(*again->snapshot());
        ASSERT_TRUE(saved == expected) << "saved, " << what << "\n" << difference(saved, expected);
    }
}

auto checkpoint_windows() {
    const auto seeds = testing::Values(1U, 2U, 3U, 4U, 5U);
    return testing::Combine(seeds, testing::Values(0, window, 2 * window));
}

INSTANTIATE_TEST_SUITE_P(Seeds, CheckpointChain, checkpoint_windows());

// One process that goes on, as a daemon does: each save is taken in on top of the last, and now and
// then saved.
TEST_P(OneChangeTest, EverySaveOfOneProcessAnswersAsIfItWereTheFirst) {
    open()->settle();
    auto watched = options(); // without a watcher an index sees the disk once, as it starts
    watched.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    const auto daemon = open(std::move(watched));
    Edits edits(GetParam());
    for (int round = 0; round < 12; ++round) {
        const auto what = "round " + std::to_string(round) + ": " + edits.one(repo(), sources());
        clock_.pass(std::chrono::minutes{1});
        const auto report = daemon->settle();
        ASSERT_FALSE(report.apply.materialized) << what << "\n" << report.apply.resolved_anew;
        ASSERT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
        const auto expected = fresh_answers();
        const auto got = answers(*report.snapshot);
        ASSERT_TRUE(got == expected) << what << "\n" << difference(got, expected);
        if (round % 4 == 3) {
            ASSERT_TRUE(daemon->checkpoint().has_value()) << what;
        }
    }
}

// What a `git pull` brings: a third of the files at once, others gone and new.
TEST_P(OneChangeTest, APullIsTakenInFromWhatWasSaved) {
    open()->settle();
    Edits edits(GetParam());
    for (int round = 0; round < 4; ++round) {
        std::string what = "round " + std::to_string(round) + ":";
        for (int edit = 0; edit < 40; ++edit) {
            what += " " + edits.one(repo(), sources()) + ",";
        }
        const auto report = open()->settle();
        ASSERT_FALSE(report.apply.materialized) << what << "\n" << report.apply.resolved_anew;
        ASSERT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
        const auto expected = fresh_answers();
        const auto got = answers(*report.snapshot);
        ASSERT_TRUE(got == expected) << what << "\n" << difference(got, expected);
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, OneChangeTest, testing::Values(1U, 2U, 3U, 4U, 5U));

using SaveEquivalence = IndexFixture;

class QueuedSaveWatcher final : public watch::Watcher {
public:
    explicit QueuedSaveWatcher(std::vector<std::string>& written) : written_(written) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        for (auto& path : written_) {
            out.push_back({watch::WatchEvent::Kind::path, std::move(path)});
        }
        written_.clear();
    }

private:
    std::vector<std::string>& written_;
};

TEST_F(SaveEquivalence, CrossFileDefinitionHead) {
    using analysis::graph::EdgeKind;
    using analysis::graph::Provenance;
    fs::remove_all(repo());
    spit(repo() / "reader.ts",
         "import { pay } from './provider';\nexport function run() { pay(); }\n");
    const auto write = [&](const std::string& text) {
        spit(repo() / "provider.ts", text);
        clock_.pass(std::chrono::minutes{1});
    };
    write("export function pay() {}\n");
    std::vector<std::string> written;
    auto watched = options();
    watched.watcher = [&](const fs::path&) { return std::make_unique<QueuedSaveWatcher>(written); };
    auto live = open(std::move(watched));
    using Range = std::array<std::uint32_t, 6>;
    using Place = std::tuple<std::string, std::string, Range, Range>;
    using Call = std::tuple<Place, EdgeKind, Provenance, unsigned>;
    const auto place = [](const indexer::IndexSnapshot& snap, auto node) {
        const auto v = indexer::view(snap, node);
        const auto& ref = snap.graph().ref(node);
        const auto& defs = snap.files()[ref.file]->extracted->surface().defs;
        const auto d = snap.row_def(ref.row);
        const auto range = [](const analysis::extract::Range& r) -> Range {
            return {r.bytes.begin, r.bytes.end, r.start_line, r.start_col, r.end_line, r.end_col};
        };
        return Place{v.path, v.name, range(defs.name_range[d]), range(defs.range[d])};
    };
    const auto answer = [&](const indexer::IndexSnapshot& snap) {
        std::vector<Place> provider;
        for (const auto row : snap.rows_of_file(snap.file_index("provider.ts").value())) {
            provider.push_back(place(snap, snap.row_node(row)));
        }
        std::vector<Call> calls;
        const auto& graph = snap.graph();
        const auto rows = indexer::resolve_symbol(snap, "reader.ts:run");
        EXPECT_EQ(rows.size(), 1U);
        for (const auto row : rows) {
            for (const auto& edge : graph.out(snap.row_node(row))) {
                if (edge.kind != EdgeKind::calls && edge.kind != EdgeKind::calls_candidate) {
                    continue;
                }
                const auto target = place(snap, edge.node);
                calls.emplace_back(target, edge.kind, edge.provenance, edge.candidates);
            }
        }
        std::ranges::sort(provider);
        std::ranges::sort(calls);
        return std::pair(std::move(provider), std::move(calls));
    };
    const auto expected = [](unsigned line, unsigned col, bool renamed = false) {
        const unsigned name_end = col + (renamed ? 4 : 3);
        const unsigned tail = name_end + 5; // () {}
        const Place at{"provider.ts", renamed ? "paid" : "pay",
                       Range{line + col, line + name_end, line, col, line, name_end},
                       Range{line + col - 9, line + tail, line, col - 9, line, tail}};
        std::vector<Call> calls;
        if (!renamed) {
            calls.emplace_back(at, EdgeKind::calls, Provenance::resolved, 0);
        }
        return std::pair(std::vector{at}, std::move(calls));
    };
    ASSERT_EQ(answer(*live->settle().snapshot), expected(0, 16));
    for (const auto& [text, want] :
         {std::pair{"export  function pay() {}\n", expected(0, 17)},
          std::pair{"\nexport  function pay() {}\n", expected(1, 17)},
          std::pair{"\nexport  function paid() {}\n", expected(1, 17, true)}}) {
        SCOPED_TRACE(text);
        write(text);
        written.emplace_back("provider.ts");
        live->catch_up();
        ASSERT_TRUE(written.empty());
        const auto saved = live->settle();
        const auto provider = saved.snapshot->file_index("provider.ts");
        ASSERT_TRUE(provider.has_value());
        ASSERT_EQ(saved.snapshot->files()[*provider]->content, core::hash128(text));
        auto fresh = options();
        fresh.cache_dir.reset();
        const auto rebuilt = open(std::move(fresh))->settle().snapshot;
        const auto got = answer(*saved.snapshot);
        EXPECT_EQ(got, want);
        EXPECT_EQ(got, answer(*rebuilt));
        ASSERT_TRUE(live->checkpoint().has_value());
        auto reopened = open();
        reopened->load_answers();
        ASSERT_EQ(reopened->load_report().source, indexer::LoadReport::Source::own);
        EXPECT_EQ(answer(*reopened->snapshot()), want);
    }
}

} // namespace
} // namespace ulsp::test
