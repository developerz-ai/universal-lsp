// One caller proven says nothing of the others: what no edge explains is told beside it, in
// every language (indexer::open_uses). Half the called methods of a Rails application have such
// a use, and each was hidden once one caller was found.
#include "engine/index/queries.hpp"
#include "engine/index/read_places.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

constexpr std::size_t unbounded = std::numeric_limits<std::size_t>::max();

/// `tool` has a method and its one proven caller, `late` one more use, on a line the index
/// makes nothing of: 40 others have a method of that name (`M#`), past the 32 candidates
/// that a reference may have.
struct Beside {
    const char* suffix;
    std::string tool;
    std::string namesake;
    std::string late;
    std::string symbol;
    int line;
};

void PrintTo(const Beside& c, std::ostream* out) {
    *out << c.suffix;
}

class BesideAProvenCaller : public NameUses, public testing::WithParamInterface<Beside> {
protected:
    std::vector<indexer::Unproven> open_uses(const std::string& spec,
                                             std::size_t proven_parses = unbounded) const {
        const std::vector<std::uint32_t> nodes{node(spec)};
        return indexer::open_uses(*snap_, nodes, true, {.root = repo()}, proven_parses);
    }

    Files files() const {
        const auto& c = GetParam();
        const std::string suffix = std::string(".") + c.suffix;
        Files out{{"tool" + suffix, c.tool}, {"late" + suffix, c.late}};
        for (int i = 0; i < 40; ++i) {
            std::string text = c.namesake;
            for (auto at = text.find('#'); at != std::string::npos; at = text.find('#')) {
                text.replace(at, 1, std::to_string(i));
            }
            out.emplace_back("many/m" + std::to_string(i) + suffix, text);
        }
        return out;
    }
};

TEST_P(BesideAProvenCaller, TheOtherUsesAreTold) {
    load(files());
    const auto& c = GetParam();
    ASSERT_EQ(indexer::proven_uses(*snap_, node(c.symbol)).calls, 1U);
    const auto told = open_uses(c.symbol);
    ASSERT_EQ(told.size(), 1U);
    ASSERT_EQ(told[0].uses.unexplained.size(), 1U);
    const auto& use = told[0].uses.unexplained[0];
    EXPECT_EQ(at(use.file, use.line),
              "late." + std::string(c.suffix) + ":" + std::to_string(c.line));
    EXPECT_TRUE(told[0].uses.complete);
}

// Counter-example: no line where the edges say it all.
TEST_P(BesideAProvenCaller, NothingIsToldWhereThereIsNoOther) {
    auto all = files();
    all.erase(all.begin() + 1);
    load(all);
    EXPECT_TRUE(open_uses(GetParam().symbol).empty());
}

// A file left unread is told too: "1 caller" and nothing else would be read as all there is.
TEST_P(BesideAProvenCaller, AFileNotReadIsNoSilence) {
    load(files());
    const auto told = open_uses(GetParam().symbol, 0);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_TRUE(told[0].uses.left || !told[0].uses.unexplained.empty());
}

INSTANTIATE_TEST_SUITE_P(
    Languages, BesideAProvenCaller,
    testing::Values(
        Beside{"py",
               "class Tool:\n    def spare(self):\n        return 1\n\n"
               "    def near(self):\n        return self.spare()\n",
               "class M#:\n    def spare(self):\n        return 1\n",
               "def late(plugin):\n    return plugin.spare()\n", "tool.py:Tool.spare", 2},
        Beside{"rb", "class Tool\n  def spare\n    1\n  end\n\n  def near\n    spare\n  end\nend\n",
               "class M#\n  def spare\n    1\n  end\nend\n",
               "class Late\n  delegate :spare, to: :tool\nend\n", "tool.rb:Tool.spare", 2},
        Beside{"ts",
               "export class Tool {\n  spare() { return 1; }\n"
               "  near() { return this.spare(); }\n}\n",
               "export class M# {\n  spare() { return 1; }\n}\n",
               "export function late(plugin: any) {\n  return plugin.spare();\n}\n",
               "tool.ts:Tool.spare", 2},
        Beside{"php",
               "<?php\nclass Tool {\n  function spare() { return 1; }\n"
               "  function near() { return $this->spare(); }\n}\n",
               "<?php\nclass M# {\n  function spare() { return 1; }\n}\n",
               "<?php\nfunction late($plugin) {\n  return $plugin->spare();\n}\n",
               "tool.php:Tool.spare", 3},
        Beside{"java",
               "class Tool {\n  int spare() { return 1; }\n  int near() { return spare(); }\n}\n",
               "class M# {\n  int spare() { return 1; }\n}\n",
               "class Late {\n  int late() { return Outside.plugin().spare(); }\n}\n",
               "tool.java:Tool.spare", 2},
        Beside{"go",
               "package tool\n\ntype Tool struct{}\n\nfunc (t Tool) Spare() int { return 1 }\n\n"
               "func (t Tool) Near() int { return t.Spare() }\n",
               "package tool\n\ntype M# struct{}\n\nfunc (m M#) Spare() int { return 1 }\n",
               "package tool\n\nfunc late() int { return outside().Spare() }\n",
               "tool.go:Tool.Spare", 3}));

// An import by the function's own name is what the edge goes by; one by another name is a use
// the edges do not have.
TEST_F(NameUses, AnImportIsToldBesideACallerOnlyByAnotherName) {
    const Files same{{"web/store.js", "export default function createStore(n) {\n  return n;\n}\n"},
                     {"web/same.js", "import createStore from './store';\n"
                                     "export function a() {\n  return createStore(1);\n}\n"}};
    const auto told = [&] {
        const std::vector<std::uint32_t> nodes{node("createStore")};
        return indexer::open_uses(*snap_, nodes, true, {.root = repo()}, unbounded);
    };
    load(same);
    ASSERT_EQ(indexer::proven_uses(*snap_, node("createStore")).calls, 1U);
    EXPECT_TRUE(told().empty());

    auto both = same;
    both.emplace_back("web/boot.js", "import make from './store';\n"
                                     "export function boot() {\n  return make(1);\n}\n");
    load(both);
    const auto found = told();
    ASSERT_EQ(found.size(), 1U);
    ASSERT_EQ(found[0].uses.aliases.size(), 1U);
    EXPECT_EQ(at(found[0].uses.aliases[0].file, found[0].uses.aliases[0].line), "web/boot.js:1");
}

// `plugin.spare()` that may be either class's is a candidate, and stands in the answer as one:
// it is not told again as a use no edge explains. What stands elsewhere stays.
TEST_F(NameUses, ACandidatesPlaceIsNotToldTwice) {
    load({{"tool.py", "class Tool:\n    def spare(self):\n        return 1\n"},
          {"other.py", "class Other:\n    def spare(self):\n        return 1\n"},
          {"late.py", "def late(plugin):\n    return plugin.spare()\n"}});
    const auto tool = node("tool.py:Tool.spare");
    const auto guesses = indexer::guessed_uses(*snap_, tool);
    ASSERT_EQ(guesses.size(), 1U);
    const auto sites = indexer::reference_sites(*snap_, tool);
    ASSERT_EQ(sites.size(), 1U);
    ASSERT_FALSE(sites[0].certain);

    indexer::NameUses uses;
    uses.unexplained.push_back({sites[0].file, sites[0].begin, sites[0].end, 1, "guess"});
    uses.unexplained.push_back({sites[0].file, 0, 5, 0, "elsewhere"});
    uses.aliases.push_back({sites[0].file, 0, 5, 0, "from tool import spare as extra"});
    indexer::drop_guessed(*snap_, tool, uses);
    ASSERT_EQ(uses.unexplained.size(), 1U);
    EXPECT_EQ(uses.unexplained[0].begin, 0U);
    EXPECT_EQ(uses.aliases.size(), 1U) << "a zero with an import by another name says so";

    // And the answer has the guess, with nothing beside it to explain.
    const std::vector<std::uint32_t> nodes{tool};
    const auto told = indexer::open_uses(*snap_, nodes, true, {.root = repo()}, unbounded);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].guesses.size(), 1U);
    EXPECT_TRUE(told[0].uses.none());
}

// Counter-example: a guessed read is no caller. Where something else is proven no answer lists
// it, so its place is not taken out of what is left to explain.
TEST_F(NameUses, APlaceThatNoAnswerListsAsAGuessStays) {
    load({{"tool.py", "class Tool:\n    def spare(self):\n        return 1\n\n"
                      "    def near(self, on):\n        on(self.spare)\n"},
          {"other.py", "class Other:\n    def spare(self):\n        return 1\n"},
          {"late.py", "def late(plugin, on):\n    on(plugin.spare)\n"}});
    const auto tool = node("tool.py:Tool.spare");
    const auto proven = indexer::proven_uses(*snap_, tool);
    ASSERT_EQ(proven.calls, 0U);
    ASSERT_EQ(proven.others, 1U);
    EXPECT_TRUE(indexer::guessed_uses(*snap_, tool).empty());
    for (const auto& site : indexer::reference_sites(*snap_, tool)) {
        if (!site.certain) {
            indexer::NameUses uses;
            uses.unexplained.push_back({site.file, site.begin, site.end, 1, "guess"});
            indexer::drop_guessed(*snap_, tool, uses);
            EXPECT_EQ(uses.unexplained.size(), 1U);
            return;
        }
    }
    FAIL() << "no guessed read";
}

/// Files that import `Till` and a file that hands it on, in languages whose imports are no
/// references of the index.
class AnImportOfTheName : public NameUses {
protected:
    void load_till() {
        load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
              {"src/lib.rs", "pub mod till;\npub mod user;\npub mod other;\npub mod bare;\n"},
              {"src/till.rs", "pub struct Till {\n    pub sum: u32,\n}\n\npub struct Drawer;\n"},
              {"src/other.rs", "pub struct Till;\n\npub fn unused() {}\n"},
              {"src/user.rs", "use crate::till::{\n    Drawer, Till,\n};\n\n"
                              "pub fn total(till: &Till, _: Drawer) -> u32 {\n    till.sum\n}\n\n"
                              "made!(Till);\n"},
              {"src/bare.rs", "pub use crate::till::{Drawer, Till};\n"}});
    }

    std::set<std::string> open(bool imports_told) const {
        const indexer::NameScan scan{.root = repo(), .imports_told = imports_told};
        std::set<std::string> out;
        for (const auto& use :
             indexer::unexplained_uses(*snap_, node("src/till.rs:Till"), scan).unexplained) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }

    std::uint64_t parses() const { return snap_->read_places().parses(); }
};

// `use grep_searcher::{Searcher, Sink};` in each of nine files that call it stood among the
// uses no edge explains, and each of those files was parsed to say so.
TEST_F(AnImportOfTheName, IsToldByAUseInItsFile) {
    load_till();
    // Handed on by a file that does not use it, and a use that the index makes nothing of.
    EXPECT_EQ(open(true), (std::set<std::string>{"src/bare.rs:1", "src/user.rs:9"}));
}

// What is written names every place: a rename that leaves the import breaks the file.
TEST_F(AnImportOfTheName, IsStillAPlaceToWrite) {
    load_till();
    EXPECT_EQ(open(false),
              (std::set<std::string>{"src/bare.rs:1", "src/user.rs:2", "src/user.rs:9"}));
}

TEST_F(AnImportOfTheName, IsKnownWithoutAParse) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub mod till;\npub mod user;\n"},
          {"src/till.rs", "pub struct Till;\n"},
          {"src/user.rs", "use crate::till::{Till};\n\npub fn total(_: Till) {}\n"}});
    EXPECT_TRUE(open(true).empty());
    EXPECT_EQ(parses(), 0U);
    EXPECT_EQ(open(false), std::set<std::string>{"src/user.rs:1"});
    EXPECT_EQ(parses(), 1U);
}

// Counter-example: the use in the file is of another symbol of that name.
TEST_F(AnImportOfTheName, OfAnotherSymbolTellsNothing) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub mod till;\npub mod user;\npub mod other;\n"},
          {"src/till.rs", "pub struct Till {\n    pub sum: u32,\n}\n"},
          {"src/other.rs", "pub struct Till;\n"},
          {"src/user.rs", "use crate::till::Till;\n\npub fn total(t: &crate::other::Till) {}\n"}});
    EXPECT_EQ(open(true), std::set<std::string>{"src/user.rs:1"});
}

// A guess is no use the answer vouches for: the import may be all there is to see.
TEST_F(AnImportOfTheName, BesideAGuessAloneIsTold) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub mod till;\npub mod other;\npub mod pick;\npub mod user;\n"},
          {"src/till.rs", "pub struct Till;\n"},
          {"src/other.rs", "pub struct Till;\n"},
          {"src/pick.rs", "pub use crate::till::*;\npub use crate::other::*;\n"},
          {"src/user.rs", "use crate::pick::Till;\n\npub fn total(_: Till) {}\n"}});
    std::size_t guesses = 0;
    for (const auto& e : snap_->graph().entity_in(node("src/till.rs:Till"))) {
        if (indexer::is_dependency(e.kind)) {
            EXPECT_FALSE(indexer::certain(e)) << "no guess: nothing is tested";
            ++guesses;
        }
    }
    EXPECT_EQ(guesses, 1U);
    EXPECT_TRUE(open(true).contains("src/user.rs:1"));
}

} // namespace
} // namespace ulsp::test
