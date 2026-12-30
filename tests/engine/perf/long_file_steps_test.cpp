// One long file: what a rename, an export or an answer asks at each of its places takes the same
// however many others it has, counted in steps (steps.hpp). Each of these went through all that
// the file defines, imports or writes, for every one.
#include "../../analysis/held_clock.hpp"
#include "../index/index_fixture.hpp"
#include "engine/edit/definition_guard.hpp"
#include "engine/index/export.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/use_lines.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp/tools/write_plan.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

/// `text` `times` over, with the number of each for `#`.
std::string numbered(int times, const std::string& text) {
    std::string out;
    for (int i = 0; i < times; ++i) {
        for (const char c : text) {
            out += c == '#' ? std::to_string(i) : std::string(1, c);
        }
    }
    return out;
}

class LongFile : public IndexFixture {
protected:
    void load(int n, const std::vector<std::pair<std::string, std::string>>& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        index_ = open(options(scratch_.path() / ("cache" + std::to_string(n))));
        snap_ = index_->settle().snapshot;
    }

    std::uint32_t node(const std::string& spec) const {
        const auto rows = indexer::resolve_symbol(*snap_, spec);
        EXPECT_FALSE(rows.empty()) << spec;
        return rows.empty() ? 0 : snap_->row_node(rows.front());
    }

    /// Steps are counted, and counting is slow: a file must not run out of time for that.
    analysis::test::HeldClock held_;
    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

/// A file of `n` places of a name, each to be judged by itself.
struct Judged {
    std::string test;
    std::string subject; // in a file of its own
    std::pair<std::string, std::string> declared;
    std::string path;
    std::string head;
    std::string each;
    std::string tail;
};

std::ostream& operator<<(std::ostream& out, const Judged& c) {
    return out << c.test;
}

class PlacesOfALongFile : public LongFile, public ::testing::WithParamInterface<Judged> {};

TEST_P(PlacesOfALongFile, AreJudgedInOnePass) {
    const Judged& c = GetParam();
    const auto cost = [&](int n) {
        load(n, {c.declared, {c.path, c.head + numbered(n, c.each) + c.tail}});
        const auto asked = node(c.subject);
        indexer::NameUses uses;
        const auto taken = steps_of([&] {
            uses = indexer::unexplained_uses(*snap_, asked, {.root = repo(), .again = true});
        });
        EXPECT_TRUE(uses.complete);
        return taken;
    };
    EXPECT_LE(growth(cost, 60), linear);
}

INSTANTIATE_TEST_SUITE_P(
    Each, PlacesOfALongFile,
    ::testing::Values(
        // name_syntax.cpp, name_places.cpp: which variable a word is.
        Judged{"Variables",
               "a.ts:shut",
               {"a.ts", "export function shut() {}\n"},
               "use.ts",
               "",
               "export function f#(shut: number) {\n  return shut + 1;\n}\n",
               ""},
        // name_members.cpp: what the class around it is built on.
        Judged{"MembersOfAnotherType",
               "Till.shut",
               {"till.py", "class Till:\n    def shut(self):\n        return 1\n"},
               "use.py",
               "class Low(dict):\n    pass\n\n\n",
               "class Low#(Low):\n    def go(self):\n        self.shut()\n\n\n",
               ""},
        // name_exports.cpp, name_members.cpp: what else the file has, and what it loads.
        Judged{"MembersOfAValue",
               "a.js:shut",
               {"a.js", "export function shut() {}\n"},
               "use.js",
               "",
               "export function f#(box#) {\n  return box#.shut();\n}\n",
               ""},
        // name_places.cpp: which statement brings a name in.
        Judged{"MembersOfWhatIsImported",
               "a.ts:shut",
               {"a.ts", "export function shut() {}\n"},
               "use.ts",
               "import { box } from './box';\n",
               "import { box# } from './box';\nbox#.shut();\n",
               ""},
        // name_elixir.cpp: which module a struct is of.
        Judged{"KeysOfAStructElixir",
               "Shop.Till.cash",
               {"lib/till.ex", "defmodule Shop.Till do\n  defstruct cash: 0\nend\n"},
               "lib/use.ex",
               "defmodule Shop.Use do\n",
               "  def f#(n), do: %Lib.Till{cash: n}\n",
               "end\n"}),
    [](const auto& made) { return made.param.test; });

// The way from the root of a tree to a comment goes by every one before it.
TEST_F(LongFile, CommentsThatNameAFunctionAreNotAskedWhatTheyHandOut) {
    const auto cost = [&](int n) {
        load(n, {{"a.ts", "export function shut() {}\nexport function go() {\n" +
                              numbered(n, "  // shut(#);\n") + "  shut();\n}\n"}});
        const auto asked = node("a.ts:shut");
        const std::vector<indexer::SitePlace> written{{.file = 0, .begin = 16}};
        indexer::HandedOut handed;
        const auto taken = steps_of(
            [&] { handed = indexer::handed_out(*snap_, asked, written, false, {.root = repo()}); });
        EXPECT_TRUE(handed.follows.empty());
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// Each call was asked of the tree whether it is a key that the function is handed out by: with
// 40,000 in one file the time that one file has was up, and the rename refused.
TEST_F(LongFile, CallsOfAFunctionAreNotAskedWhatTheyHandOut) {
    const auto cost = [&](int n) {
        load(n, {{"a.ts", "export function shut() {}\nexport function go() {\n" +
                              numbered(n, "  shut();\n") + "}\n"}});
        const auto asked = node("a.ts:shut");
        const std::vector<indexer::SitePlace> written{{.file = 0, .begin = 16}};
        indexer::HandedOut handed;
        const auto taken = steps_of(
            [&] { handed = indexer::handed_out(*snap_, asked, written, false, {.root = repo()}); });
        EXPECT_TRUE(handed.follows.empty());
        return taken;
    };
    EXPECT_LE(growth(cost, 200), linear);
}

// use_lines.cpp: each of the functions of a file is an edge to the hub.
TEST_F(LongFile, TheLinesOfManyUsersAreFoundInOnePass) {
    const auto cost = [&](int n) {
        load(n, {{"a.py", "def shut():\n    return 1\n"},
                 {"use.py", "from a import shut\n" +
                                numbered(n, "\n\ndef f#(x):\n    shut()\n    x.shut()\n")}});
        const auto hub = node("a.py:shut");
        std::vector<indexer::UseEdge> edges;
        for (int i = 0; i < n; ++i) {
            edges.push_back({node("f" + std::to_string(i)), hub, indexer::EdgeProof::guess});
        }
        std::vector<indexer::UseLines> lines;
        const auto taken =
            steps_of([&] { lines = indexer::use_lines(*snap_, edges, {.root = repo()}, {}); });
        EXPECT_EQ(lines.size(), edges.size());
        return taken;
    };
    EXPECT_LE(growth(cost, 60), linear);
}

// export.cpp: each definition has its uses looked for in the same file.
TEST_F(LongFile, IsExportedInOnePass) {
    const auto cost = [&](int n) {
        load(n, {{"a.py", "def f():\n    return 1\n" +
                              numbered(n, "\n\ndef g#():\n    return f()\n\n\ng#()\n")}});
        std::ostringstream out;
        const auto taken = steps_of([&] { indexer::export_scip(*snap_, repo(), out); });
        EXPECT_GT(out.str().size(), static_cast<std::size_t>(n));
        return taken;
    };
    EXPECT_LE(growth(cost, 60), linear);
}

// edit/definition_guard.cpp: each definition of the file is found again, past every edit.
TEST(LongFileEdit, IsComparedWithWhatItWasInOnePass) {
    const auto& languages = analysis::parse::LanguageRegistry::builtin();
    const auto& python = *languages.find("python");
    const auto cost = [&](int n) {
        const auto text = numbered(n, "def shut():\n    # of #\n    return shut()\n\n\n");
        std::vector<edit::TextEdit> edits;
        for (auto at = text.find("shut"); at != std::string::npos; at = text.find("shut", at + 1)) {
            const auto begin = static_cast<std::uint32_t>(at);
            edits.push_back({begin, begin + 4, "locked"});
        }
        const auto now = edit::apply_edits(text, edits);
        const auto before = edit::read_definitions(languages, python, text);
        const auto after = edit::read_definitions(languages, python, now);
        std::vector<edit::Harm> harm;
        const auto taken = steps_of([&] { harm = edit::harm(before, edits, after, {}); });
        EXPECT_TRUE(harm.empty());
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// The same where one edit writes them all anew.
TEST(LongFileEdit, IsComparedInOnePassWhereItIsWrittenAnew) {
    const auto& languages = analysis::parse::LanguageRegistry::builtin();
    const auto& python = *languages.find("python");
    const auto cost = [&](int n) {
        const auto text = numbered(n, "def shut#():\n    return #\n\n\n");
        const std::vector<edit::TextEdit> edits{
            {0, static_cast<std::uint32_t>(text.size()), text + "\n"}};
        const auto now = edit::apply_edits(text, edits);
        const auto before = edit::read_definitions(languages, python, text);
        const auto after = edit::read_definitions(languages, python, now);
        std::vector<edit::Harm> harm;
        const auto taken = steps_of([&] { harm = edit::harm(before, edits, after, {}); });
        EXPECT_TRUE(harm.empty());
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// `keep` may name every line that a refusal listed, and each place is held against it.
TEST_F(LongFile, PlacesThatAreKeptAreFoundAmongAllThatAre) {
    load(0, {{"a.py", "def shut():\n    return 1\n"}});
    const auto cost = [&](int n) {
        std::vector<std::string> places;
        std::vector<mcp::detail::RenameSite> sites;
        for (int i = 1; i <= n; ++i) {
            places.push_back("a.py:" + std::to_string(i));
            sites.push_back({.file = 0,
                             .begin = 0,
                             .line = static_cast<std::uint32_t>(i),
                             .kind = mcp::detail::RenameSite::Kind::unexplained,
                             .code = {}});
        }
        std::size_t kept = 0;
        std::size_t listed = 0;
        const auto taken = steps_of([&] {
            const mcp::detail::Keep keep(places);
            mcp::detail::OpenSites open;
            for (const auto& site : sites) {
                kept += keep.covers("a.py", site.line) ? 1U : 0U;
                open.push_back(&site);
            }
            listed = mcp::detail::places_to_keep(*snap_, open, {}).size();
        });
        EXPECT_EQ(kept, static_cast<std::size_t>(n));
        EXPECT_EQ(listed, static_cast<std::size_t>(n));
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

} // namespace
} // namespace ulsp::test
