// What code runs without writing its name (modifier::implicit), asked for: by a typed name, by
// what it uses, by who uses it, and whether nothing does.
#include "engine/index/architecture.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/explore_rank.hpp"
#include "engine/index/export.hpp"
#include "engine/index/live_index.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/render/uses.hpp"
#include "index/file_judge.hpp"
#include "index/scan_misses.hpp"
#include "index/through_bases.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Names = std::vector<std::string>;
using indexer::Row;

class ImplicitUses : public IndexFixture {
protected:
    void SetUp() override {
        fs::remove_all(repo());
        spit(repo() / "till.hpp", "namespace shop {\nint look();\nint shut();\nstruct Till {\n"
                                  "  ~Till() { shut(); }\n"                                // 5
                                  "  int operator[](int i) const { return look(); }\n"     // 6
                                  "  int operator()(int i) const { return i; }\n"          // 7
                                  "  bool operator==(int i) const;\n"                      // 8
                                  "  bool operator==(long i) const { return true; }\n"     // 9
                                  "  explicit operator bool() const { return look(); }\n"  // 10
                                  "  operator std::string() const;\n"                      // 11
                                  "  void never() {}\n};\n"                                // 12
                                  "struct Drawer {\n  ~Drawer() {}\n"                      // 15
                                  "  int operator[](int i) const { return i; }\n};\n}\n"); // 16
        spit(repo() / "till.cpp", "#include \"till.hpp\"\nnamespace shop {\n"
                                  "bool Till::operator==(int i) const { return look(); }\n"    // 3
                                  "Till::operator std::string() const { return {}; }\n}\n"     // 4
                                  "int precedence() { return 1; }\n"                           // 6
                                  "void run(shop::Till& t) { t[1]; t(2); if (t == 3) {} }\n"); // 7
        spit(repo() / "row.dart", "class Row {\n  bool operator ==(Object o) => true;\n}\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    /// Takes in the files written since.
    void read_again() {
        index_.reset();
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::string place(Row row) const {
        const auto v = indexer::view(*snap_, snap_->row_node(row));
        return v.path + ":" + std::to_string(v.line);
    }

    Names places(const std::string& spec) const {
        Names out;
        for (const auto row : indexer::resolve_symbol(*snap_, spec)) {
            out.push_back(place(row));
        }
        std::ranges::sort(out);
        return out;
    }

    /// As `map` leaves out what NameUses::none() is false of; no text is searched for a name here.
    Names unreferenced() const {
        Names out;
        const indexer::NameScan scan{.root = repo()};
        indexer::ScanTime time(scan);
        indexer::ThroughBases through(*snap_, scan, time);
        for (const auto row : indexer::unreferenced(*snap_, snap_->languages(), {true, {}})) {
            indexer::NameUses uses;
            through.tell(snap_->row_node(row), uses);
            if (!uses.overrides_unseen) {
                out.emplace_back(snap_->symbols().qualified_name(row));
            }
        }
        std::ranges::sort(out);
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(ImplicitUses, ASpecNamesThemAsTheyAreWritten) {
    EXPECT_EQ(places("Till::operator[]"), Names{"till.hpp:6"});
    EXPECT_EQ(places("shop::Till::operator []"), Names{"till.hpp:6"});
    EXPECT_EQ(places("shop::Till::operator [ ](int)"), Names{"till.hpp:6"});
    EXPECT_EQ(places("::shop::Till::operator[]"), Names{"till.hpp:6"});
    EXPECT_EQ(places("till.hpp:Till::operator[]"), Names{"till.hpp:6"});
    EXPECT_EQ(places("operator[]"), (Names{"till.hpp:16", "till.hpp:6"}));
    EXPECT_EQ(places("Till::operator()"), Names{"till.hpp:7"});
    EXPECT_EQ(places("~Till"), Names{"till.hpp:5"});
    EXPECT_EQ(places("Till::~Till"), Names{"till.hpp:5"});
    EXPECT_EQ(places("operator bool"), Names{"till.hpp:10"});
    EXPECT_EQ(places("Till::operator bool"), Names{"till.hpp:10"});
    EXPECT_EQ(places("Till::operator std::string"), (Names{"till.cpp:4", "till.hpp:11"}));
    EXPECT_EQ(places("Till::operator<<"), Names{});
    EXPECT_EQ(places("::Till::operator[]"), Names{}) << "it is in shop";
}

/// Case and separators may differ from what was asked, signs that are the name may not:
/// `operator<` is none of the operators there are, and `~Row` is not `Row`.
TEST_F(ImplicitUses, OneThatIsNotThereIsNoOther) {
    for (const std::string spec : {"operator<", "operator<=>", "operator new", "~Row", "~run"}) {
        EXPECT_EQ(places(spec), Names{}) << spec;
        EXPECT_TRUE(indexer::rows_named(snap_->symbols(), spec).empty()) << spec;
    }
    EXPECT_EQ(places("row"), Names{"row.dart:1"});
    EXPECT_EQ(places("till"), Names{"till.hpp:4"}) << "and not its destructor";
    EXPECT_EQ(indexer::rows_named(snap_->symbols(), "till").size(), 1U);
}

/// `new` and `new[]` are two, and the comma is a name where its parameters follow it.
TEST_F(ImplicitUses, TheOneAskedIsNotItsNeighbour) {
    spit(repo() / "pool.hpp", "struct Pool {\n  void* operator new(unsigned long n);\n"
                              "  void* operator new[](unsigned long n);\n"
                              "  void operator delete(void* p);\n"
                              "  void operator delete[](void* p);\n"
                              "  Pool operator,(const Pool& o) const;\n};\n");
    read_again();
    EXPECT_EQ(places("operator new"), Names{"pool.hpp:2"});
    EXPECT_EQ(places("operator new []"), Names{"pool.hpp:3"});
    EXPECT_EQ(places("Pool::operator delete"), Names{"pool.hpp:4"});
    EXPECT_EQ(places("Pool::operator delete [ ]"), Names{"pool.hpp:5"});
    EXPECT_EQ(places("operator,(const Pool&)"), Names{"pool.hpp:6"});
}

/// An example is meant where the program has none, and of several the one whose owner fits best.
TEST_F(ImplicitUses, OfExamplesInDocumentsTheOwnerDecidesToo) {
    const auto example = [](const std::string& before, const std::string& type,
                            const std::string& after) {
        return "# Use\n\n```cpp\n" + before + "struct " + type +
               " {\n  int operator[](int i) const { return i; }\n};\n" + after + "```\n";
    };
    spit(repo() / "docs/a.md", example("namespace shop { ", "Case", "}\n"));
    spit(repo() / "docs/b.md", example("", "Case", ""));
    spit(repo() / "docs/c.md", example("", "Case", ""));
    spit(repo() / "docs/d.md", example("", "Till", ""));
    read_again();
    EXPECT_EQ(places("shop::Case::operator[]"), Names{"docs/a.md:5"});
    EXPECT_EQ(places("Case::operator[]"), (Names{"docs/b.md:5", "docs/c.md:5"}));
    EXPECT_EQ(places("Till::operator[]"), Names{"till.hpp:6"}) << "the program's own";
}

/// Nothing but signs, or no ASCII at all: what is left of either without its signs is nothing, and
/// that all of them have in common.
TEST_F(ImplicitUses, ADottedSignAndOneThatIsNoAsciiAreNamesOfTheirOwn) {
    spit(repo() / "till.swift", "struct Case {\n"
                                "  static func + (a: Case, b: Case) -> Case { a }\n"
                                "  static func .+ (a: Case, b: Case) -> Case { a }\n"
                                "  static func ∘ (a: Case, b: Case) -> Case { a }\n}\n");
    spit(repo() / "Till.hs", "module Till where\na .&. b = a\na <.> b = a\n");
    spit(repo() / "till.py", "def 计():\n    return 1\n\n\ndef größe():\n    return 2\n");
    read_again();
    EXPECT_EQ(places("Case.+"), Names{"till.swift:2"});
    EXPECT_EQ(places("Case..+"), Names{"till.swift:3"});
    EXPECT_EQ(places(".+"), Names{"till.swift:3"});
    EXPECT_EQ(places("∘"), Names{"till.swift:4"});
    EXPECT_EQ(places(".&."), Names{"Till.hs:2"});
    EXPECT_EQ(places("<.>"), Names{"Till.hs:3"});
    EXPECT_EQ(places("Größe"), Names{"till.py:5"}) << "case may differ";
    for (const std::string spec : {".-", ".|.", "<|.", "√", "Case.√", "数", "grüße"}) {
        EXPECT_EQ(places(spec), Names{}) << spec;
        EXPECT_TRUE(indexer::rows_named(snap_->symbols(), spec).empty()) << spec;
    }
}

/// Dart's is named `==`: both ways of writing it are one question, C++'s own first.
TEST_F(ImplicitUses, TheSignIsTheSameWithTheWordAndWithout) {
    EXPECT_EQ(places("Row.=="), Names{"row.dart:2"});
    EXPECT_EQ(places("Row.operator=="), Names{"row.dart:2"});
    EXPECT_EQ(places("Till::=="), (Names{"till.cpp:3", "till.hpp:8", "till.hpp:9"}));
}

TEST_F(ImplicitUses, ADeclarationAndItsDefinitionAreOneAndOverloadsAreNot) {
    const auto rows = indexer::resolve_symbol(*snap_, "Till::operator==");
    ASSERT_EQ(rows.size(), 3U);
    std::vector<std::uint32_t> nodes;
    nodes.reserve(rows.size());
    for (const Row row : rows) {
        nodes.push_back(snap_->graph().canonical(snap_->row_node(row)));
    }
    std::ranges::sort(nodes);
    const auto again = std::ranges::unique(nodes);
    EXPECT_EQ(again.begin() - nodes.begin(), 2);
    EXPECT_EQ(indexer::named_symbols(*snap_, "Till::operator std::string").size(), 1U);
}

TEST_F(ImplicitUses, WhatOneUsesIsItsOwn) {
    const auto users = [&](const std::string& spec) {
        const auto rows = indexer::resolve_symbol(*snap_, spec);
        EXPECT_FALSE(rows.empty()) << spec;
        Names out;
        for (const auto& item :
             indexer::impact(*snap_, {snap_->row_node(rows.front())}, 1, false).items) {
            out.push_back(indexer::view(*snap_, item.node).name);
        }
        std::ranges::sort(out);
        return out;
    };
    EXPECT_EQ(users("shut"), Names{"shop::Till::~Till"});
    EXPECT_EQ(users("look"), (Names{"shop::Till::operator bool",
                                    "shop::Till::operator==", "shop::Till::operator[]"}));
}

TEST_F(ImplicitUses, ExploreFindsTheOneAsked) {
    const auto first = [&](const std::string& query) {
        const auto ranked = indexer::rank_for_explore(*snap_, repo(), query, 5);
        return ranked.symbols.empty() ? "" : place(ranked.symbols.front().row);
    };
    EXPECT_EQ(first("Till::operator[]"), "till.hpp:6");
    EXPECT_EQ(first("Drawer::operator[]"), "till.hpp:16");
    EXPECT_EQ(first("~Till"), "till.hpp:5");
    EXPECT_EQ(first("operator bool"), "till.hpp:10");
    EXPECT_EQ(first("operator precedence"), "till.cpp:6") << "two words of English";
}

/// `t[1]` names no `operator[]`: that nothing was found says nothing.
TEST_F(ImplicitUses, NoneIsCalledUnused) {
    EXPECT_EQ(unreferenced(),
              (Names{"Row", "precedence", "run", "shop::Drawer", "shop::Till::never"}));
    const auto row = indexer::resolve_symbol(*snap_, "Drawer::operator[]").front();
    indexer::NameUses uses;
    const indexer::NameScan scan{.root = repo()};
    indexer::ScanTime time(scan);
    indexer::ThroughBases(*snap_, scan, time).tell(snap_->row_node(row), uses);
    EXPECT_TRUE(uses.implicit);
    EXPECT_FALSE(uses.none());
}

/// What is behind `operator` is one name, whatever separators the type in it has.
TEST_F(ImplicitUses, ScipHasTheNameWhole) {
    std::set<std::string> symbols;
    for (const std::string spec : {"till.cpp:Till::operator std::string", "till.cpp:Till::=="}) {
        for (const auto row : indexer::resolve_symbol(*snap_, spec)) {
            symbols.insert(indexer::scip_symbol(*snap_, row));
        }
    }
    const std::string till = "ulsp . . . `till.cpp`/shop#Till#";
    EXPECT_EQ(symbols, (std::set<std::string>{till + "`operator std::string`().",
                                              till + "`operator==`()."}));
}

class ImplicitUsesOfOthers : public ImplicitUses {
protected:
    void SetUp() override {}

    /// What of `text`, a program where only `never` in some spelling is unused, is said to be.
    Names unused(const std::string& path, const std::string& text) {
        fs::remove_all(repo());
        spit(repo() / path, text);
        read_again();
        auto all = unreferenced();
        std::erase_if(all, [](const std::string& n) { return n == "Till" || n == "A.Till"; });
        return all;
    }
};

TEST_F(ImplicitUsesOfOthers, NorAreTheyInTheOtherLanguages) {
    EXPECT_EQ(unused("a.cs", "class Till {\n  int this[int i] { get { return i; } }\n"
                             "  public static Till operator +(Till a, Till b) => a;\n"
                             "  public static explicit operator bool(Till a) => true;\n"
                             "  ~Till() { }\n  void Never() {}\n}\n"),
              Names{"Till.Never"});
    EXPECT_EQ(unused("a.dart", "class Till {\n  int operator [](int i) => i;\n"
                               "  bool operator ==(Object o) => true;\n  void never() {}\n}\n"),
              Names{"Till.never"});
    EXPECT_EQ(unused("a.swift",
                     "class Till {\n  static func == (a: Till, b: Till) -> Bool { true }\n"
                     "  subscript(i: Int) -> Int { i }\n  deinit { }\n"
                     "  func never() {}\n}\n"),
              Names{"Till.never"});
    EXPECT_EQ(unused("a.scala", "class Till {\n  def +(o: Till): Till = o\n"
                                "  def apply(i: Int): Int = i\n  def never(): Int = 1\n}\n"),
              Names{"Till.never"});
    EXPECT_EQ(unused("a.kt", "class Till {\n  operator fun get(i: Int): Int = i\n"
                             "  fun never() {}\n}\n"),
              Names{"Till.never"});
    EXPECT_EQ(unused("a.rb", "class Till\n  def []=(i, v)\n  end\n  def <=>(o)\n  end\n"
                             "  def never\n  end\nend\n"),
              Names{"Till::never"});
    EXPECT_EQ(unused("a.py", "class Till:\n    def __getitem__(self, i):\n        return i\n\n"
                             "    def never(self):\n        return 1\n"),
              Names{"Till.never"});
    EXPECT_EQ(unused("a.rs", "struct Till;\nimpl std::ops::Index<usize> for Till {\n"
                             "    type Output = i32;\n"
                             "    fn index(&self, i: usize) -> &i32 { &1 }\n}\n"
                             "impl Drop for Till {\n    fn drop(&mut self) {}\n}\n"
                             "impl Till {\n    fn never(&self) {}\n}\n"),
              Names{"Till::never"});
    EXPECT_EQ(unused("a.php", "<?php\nclass Till {\n  function __destruct() {}\n"
                              "  private function __clone() {}\n  function never() {}\n}\n"),
              Names{"Till::never"});
    EXPECT_EQ(unused("a.lua", "local Till = {}\nfunction Till:__add(o) end\n"
                              "function Till:never() end\nreturn Till\n"),
              Names{"Till.never"});
    EXPECT_EQ(unused("a.ts", "class Till {\n  toString() { return '' }\n  never() {}\n}\n"),
              Names{"Till.never"});
}

using SaveEquivalence = IndexFixture;

TEST_F(SaveEquivalence, PhpTraitQueryDoesNotCountAPrefix) {
    // The trait, 128 users and 127 distinct bases make 256 types: as many as the bound that is
    // asked for here. Without one a class that is built on by more is gone through to its end.
    constexpr int kBases = 127;
    fs::remove_all(repo());
    spit(repo() / "Soft.php", "<?php\ntrait Soft { function perform() {} }\n"
                              "class Control { function never() {} }\n");
    Names paths;
    const auto shard = [&](int begin, int end) {
        std::string text = "<?php\n";
        for (int i = begin; i < end; ++i) {
            const auto name = std::to_string(i);
            if (i < kBases) {
                text += "class Base" + name + " { function perform() {} }\n";
            }
            text += "class User" + name + " extends Base" + (i < kBases ? name : "0") +
                    " { use Soft; }\n";
        }
        paths.push_back("users" + std::to_string(1000 + begin) + ".php");
        spit(repo() / paths.back(), text);
    };
    shard(0, 1);
    shard(1, 64);
    shard(64, 128);
    shard(128, 192);
    shard(192, 257);
    auto fresh = options();
    fresh.cache_dir.reset();
    const auto extracted = open(std::move(fresh))->settle().snapshot;
    const auto check = [&](bool rank, bool reverse, std::size_t shards, const Names& expected,
                           bool within) {
        SCOPED_TRACE(testing::Message() << rank << '/' << reverse << '/' << shards);
        std::vector<std::shared_ptr<indexer::FileRecord>> upserts;
        for (const auto& record : extracted->files()) {
            const auto it = std::ranges::find(paths, record->path);
            const auto n = static_cast<std::size_t>(it - paths.begin());
            if (record->path == "Soft.php" || n < shards) {
                upserts.push_back(std::make_shared<indexer::FileRecord>(*record));
                if (rank && n < shards) {
                    upserts.back()->path = paths[paths.size() - 1 - n];
                }
            }
        }
        std::ranges::sort(upserts, {}, [](const auto& record) { return record->path; });
        if (reverse) {
            std::ranges::reverse(upserts);
        }
        indexer::LiveIndex live(fs::canonical(repo()).string(), registry_);
        ASSERT_EQ(live.apply(upserts, {}).upserted, shards + 1);
        const auto snap = live.publish({}, nullptr);
        const auto rows = indexer::resolve_symbol(*snap, "Soft::perform");
        ASSERT_EQ(rows.size(), 1U);
        const auto node = snap->row_node(rows.front());
        const auto bounded = indexer::overridden_beside(*snap, node, 256);
        EXPECT_EQ(bounded.complete, within);
        EXPECT_EQ(bounded.targets.empty(), !within); // no prefix of them
        const auto beside = indexer::overridden_beside(*snap, node);
        EXPECT_TRUE(beside.complete);
        Names targets;
        for (const auto target : beside.targets) {
            targets.push_back(indexer::view(*snap, target).name);
        }
        std::ranges::sort(targets);
        EXPECT_EQ(targets, expected);
        indexer::NameUses uses;
        const indexer::NameScan scan{.root = repo()};
        indexer::ScanTime time(scan);
        indexer::ThroughBases(*snap, scan, time).tell(node, uses);
        EXPECT_TRUE(uses.complete);
        EXPECT_FALSE(uses.relationship_limited);
        const auto unused = indexer::unreferenced(*snap, snap->languages(), {true, {"Soft.php"}});
        EXPECT_EQ(std::ranges::find(unused, rows.front()), unused.end());
        const auto control = indexer::resolve_symbol(*snap, "Control::never");
        ASSERT_EQ(control.size(), 1U);
        EXPECT_NE(std::ranges::find(unused, control.front()), unused.end());
    };
    check(false, false, 1, {"Base0::perform"}, true);
    Names at_limit;
    for (int i = 0; i < kBases; ++i) {
        at_limit.push_back("Base" + std::to_string(i) + "::perform");
    }
    std::ranges::sort(at_limit);
    for (bool rank : {false, true}) {
        for (bool reverse : {false, true}) {
            check(rank, reverse, 3, at_limit, true);
            check(rank, reverse, paths.size(), at_limit, false);
        }
    }
}

using PhpRelationshipQuery = IndexFixture;

TEST_F(PhpRelationshipQuery, HeuristicBasesKeepTheirGuessedCallers) {
    fs::remove_all(repo());
    spit(repo() / "A.cs", "abstract partial class A { public abstract void F(); }\n");
    spit(repo() / "More.cs", "abstract partial class A { public void G() {} }\n");
    spit(repo() / "B.cs", "class B : A { public override void F() {} }\n"
                          "class User { public void Run(A a) { a.F(); } }\n");
    const auto snap = open()->settle().snapshot;
    const auto rows = indexer::resolve_symbol(*snap, "B.F");
    ASSERT_EQ(rows.size(), 1U);
    const auto node = snap->row_node(rows.front());
    const auto edges = snap->graph().entity_out(node, analysis::graph::EdgeKind::overrides);
    ASSERT_EQ(edges.size(), 1U);
    ASSERT_FALSE(indexer::certain(edges.front()));
    EXPECT_EQ(indexer::overridden_by(*snap, node), std::vector{edges.front().node});
    const auto check = [&](const auto& uses) {
        EXPECT_TRUE(std::ranges::any_of(uses, [&](const auto& e) {
            return indexer::view(*snap, e.node).name == "User.Run" && !indexer::certain(e);
        }));
    };
    check(indexer::uses_of(*snap, node));
    check(indexer::UsesWalk(*snap).uses_of(node));
    indexer::NameUses uses;
    const indexer::NameScan scan{.root = repo()};
    indexer::ScanTime time(scan);
    indexer::ThroughBases(*snap, scan, time).tell(node, uses);
    EXPECT_FALSE(uses.overrides_unseen);
    EXPECT_EQ(uses.through, 1U);
}

TEST_F(PhpRelationshipQuery, BesideWalkDoesNotPickAnAmbiguousMethod) {
    spit(repo() / "Soft.php", "<?php\ntrait Soft { function perform() {} }\n");
    spit(repo() / "User.php", "<?php\nclass Base {\n"
                              "  function perform(int $n) {}\n"
                              "  function perform(string $s) {}\n}\n"
                              "class User extends Base { use Soft; }\n");
    const auto snap = open()->settle().snapshot;
    const auto rows = indexer::resolve_symbol(*snap, "Soft::perform");
    ASSERT_EQ(rows.size(), 1U);
    const auto node = snap->row_node(rows.front());
    EXPECT_TRUE(indexer::overridden_by(*snap, node).empty());
    const auto result = indexer::overridden_beside(*snap, node);
    EXPECT_FALSE(result.complete);
    EXPECT_TRUE(result.targets.empty());
}

TEST(PhpRelationshipUses, ARelationshipLimitDoesNotMaskFileMisses) {
    indexer::NameUses uses;
    uses.complete = false;
    uses.relationship_limited = true;
    indexer::ScanMisses budget;
    budget.left(0, 0);
    budget.tell(0, uses);
    EXPECT_TRUE(uses.left);
    EXPECT_EQ(uses.unread, 1U);
    EXPECT_EQ(render::cut_short(uses),
              "the override relationship search did not finish; "
              "1 file that may use the name was not read: `relations` reads all");

    indexer::ScanMisses deadline;
    deadline.late(1);
    deadline.tell(0, uses);
    indexer::ScanMisses another_budget;
    another_budget.left(0, 2);
    another_budget.tell(0, uses);
    EXPECT_FALSE(uses.left);
    EXPECT_EQ(uses.unread, 3U);
    EXPECT_EQ(render::cut_short(uses),
              "the override relationship search did not finish; "
              "the deadline stopped the search for the name: 3 files were not read");
}

} // namespace
} // namespace ulsp::test
