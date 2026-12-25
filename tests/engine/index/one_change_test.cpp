// A command that takes in one change and ends, again and again: each starts from what the one
// before it saved, and reads of it what the change comes by (indexer::SavedIndex). What it
// answers, and what it saves, has to be what an index of the same files made from nothing says.
// tests/analysis/random_saves_test.cpp holds the graph to that for more languages and edits;
// this has the cache between two edits.
#include "index_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class OneChangeTest : public IndexFixture {
protected:
    OneChangeTest() {
        for (int i = 0; i < 30; ++i) {
            spit(repo() / module_path(i), module(i));
        }
        age(repo());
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
        const auto dir = scratch_.path() / "fresh";
        fs::remove_all(dir);
        return answers(*open(options(dir))->settle().snapshot);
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

TEST_F(OneChangeTest, EveryStartFromTheLastOneAnswersAsIfItWereTheFirst) {
    open()->settle(); // saved as it closes
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        Edits edits(seed);
        for (int round = 0; round < 40; ++round) {
            std::string what = edits.one(repo(), sources());
            for (std::size_t more = edits.below(8); more >= 6; --more) {
                what += ", " + edits.one(repo(), sources());
            }
            const auto report = open()->settle();
            ASSERT_FALSE(report.apply.materialized) << what;
            ASSERT_TRUE(report.apply.problems.empty()) << report.apply.problems.front();
            const auto expected = fresh_answers();
            const auto got = answers(*report.snapshot);
            ASSERT_EQ(got.size(), expected.size())
                << "seed " << seed << ", round " << round << ": " << what << "\n"
                << difference(got, expected);
            ASSERT_TRUE(got == expected)
                << "seed " << seed << ", round " << round << ": " << what << "\n"
                << difference(got, expected);
            const auto again = open(); // with nothing to do, what the one before it wrote
            again->settle();
            again->load_answers();
            const auto saved = answers(*again->snapshot());
            ASSERT_TRUE(saved == expected)
                << "saved, seed " << seed << ", round " << round << ": " << what << "\n"
                << difference(saved, expected);
        }
    }
}

} // namespace
} // namespace ulsp::test
