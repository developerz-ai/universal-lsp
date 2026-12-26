// A use that can mean several definitions, all of them asked about (engine/index/whole_sets.hpp):
// whichever it means is one of them, so it is proven of them all and of none alone.
#include "engine/index/affected.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/whole_sets.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

using Names = std::vector<std::string>;

class WholeSets : public IndexFixture {
protected:
    void settle() {
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::vector<std::uint32_t> nodes(std::string_view spec) const {
        std::vector<std::uint32_t> out;
        for (const auto row : indexer::resolve_symbol(*snap_, spec)) {
            out.push_back(snap_->row_node(row));
        }
        return out;
    }

    indexer::Impact impact(std::vector<std::uint32_t> seeds, std::uint32_t depth = 3) const {
        return indexer::impact(*snap_, std::move(seeds), depth, false);
    }

    /// "name depth", and "/N" where a whole set of N proves it.
    Names proven(const indexer::Impact& impact) const {
        Names out;
        for (const auto& item : impact.items) {
            out.push_back(indexer::view(*snap_, item.node).name + " " + std::to_string(item.depth) +
                          (item.whole_set == 0 ? "" : "/" + std::to_string(item.whole_set)));
        }
        std::ranges::sort(out);
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(WholeSets, AUseOfOneOfThemIsProvenOfAllAndOfNoneAlone) {
    spit(repo() / "row/row.cpp",
         "struct Row {\n  int& cellAt(int i);\n  const int& cellAt(int i) const;\n};\n"
         "int readCell(Row& r) { return r.cellAt(1); }\nint readRow(Row& r) { return readCell(r); "
         "}\n");
    settle();
    const auto twins = nodes("Row::cellAt");
    ASSERT_EQ(twins.size(), 2U);
    const auto both = impact(twins);
    EXPECT_EQ(proven(both), (Names{"readCell 1/2", "readRow 2"}));
    EXPECT_EQ(both.uncertain, 0U);
    const auto one = impact({twins.front()});
    EXPECT_EQ(proven(one), Names{});
    EXPECT_EQ(one.uncertain, 1U);
    EXPECT_TRUE(indexer::unproven_together(*snap_, twins).empty());
    EXPECT_EQ(indexer::unproven_together(*snap_, std::span(twins).first(1)).size(), 1U);
}

TEST_F(WholeSets, WhatOnlyHasTheNameStaysAGuessOfThemAll) {
    // `Client` is a gem's; Banks::Client, opened twice, has the name.
    spit(repo() / "lib/bank_a.rb", "module Banks\n  class Client\n    def go; end\n  end\nend\n");
    spit(repo() / "lib/bank_b.rb", "module Banks\n  class Client\n    def stop; end\n  end\nend\n");
    spit(repo() / "app/use_client.rb", "def call_the_gem\n  Client\nend\n");
    settle();
    const auto places = nodes("Banks::Client");
    ASSERT_EQ(places.size(), 2U);
    const auto both = impact(places);
    EXPECT_EQ(proven(both), Names{});
    EXPECT_EQ(both.uncertain, 1U);
    EXPECT_EQ(indexer::unproven_together(*snap_, places).size(), 2U);
}

// `new Till()` can mean either file's part of the class: it means the class, and every question
// about it says so, not the walk alone.
TEST_F(WholeSets, AClassInTwoFilesIsUsedAsOne) {
    spit(repo() / "shop/Shop.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n");
    spit(repo() / "shop/Till.cs",
         "namespace Shop;\npublic partial class Till { public void Open() {} }\n");
    spit(repo() / "shop/Cash.cs",
         "namespace Shop;\npublic partial class Till { public void Count() {} }\n");
    spit(repo() / "shop/Desk.cs", "namespace Shop;\npublic class Desk {\n"
                                  "  public object Make() { return new Till(); }\n}\n");
    settle();
    const auto places = nodes("Till");
    ASSERT_EQ(places.size(), 2U);
    EXPECT_EQ(impact(places).items.size(), 1U);
    const auto sure = [](const std::vector<indexer::QueryEdge>& uses) {
        return std::ranges::count_if(uses, [](const auto& e) {
            return indexer::is_dependency(e.kind) && indexer::certain(e);
        });
    };
    EXPECT_EQ(sure(indexer::uses_of(*snap_, places.front())), 0) << "one of them alone";
    EXPECT_EQ(sure(indexer::uses_of(*snap_, places)), 1);
    EXPECT_FALSE(indexer::proven_uses(*snap_, places).none());
    EXPECT_TRUE(indexer::guessed_uses(*snap_, places).empty());
    const auto told = indexer::relations(*snap_, places, false);
    EXPECT_EQ(told.incoming.size(), 1U);
    EXPECT_EQ(told.uncertain_incoming, 0U);
}

// A function that uses two of them: the proof for `shut`, both of which are asked about, says
// nothing of the one `open`.
TEST_F(WholeSets, AProofForOneNameIsNoneForAnother) {
    spit(repo() / "row/row.cpp",
         "struct Row {\n  int& open(int i);\n  const int& open(int i) const;\n"
         "  int& shut(int i);\n  const int& shut(int i) const;\n};\n"
         "int both(Row& r) { return r.open(1) + r.shut(1); }\n");
    settle();
    const auto opens = nodes("Row::open");
    auto asked = nodes("Row::shut");
    ASSERT_EQ(opens.size(), 2U);
    ASSERT_EQ(asked.size(), 2U);
    asked.push_back(opens.front());
    EXPECT_EQ(indexer::unproven_together(*snap_, asked), std::vector{opens.front()});
}

// Of a class with several places all or none: a use of one is a use of the class. No language makes
// a use that can mean one of its places and another symbol, for whatever finds one by the name
// finds each; so the two are asked about beside a symbol that nothing uses, and one alone.
TEST_F(WholeSets, TheClaimIsOfTheClassAndNotOfItsPlace) {
    spit(repo() / "shop/Shop.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n");
    spit(repo() / "shop/Till.cs", "namespace Shop;\npublic partial class Till { }\n");
    spit(repo() / "shop/Cash.cs", "namespace Shop;\npublic partial class Till { }\n");
    spit(repo() / "shop/Desk.cs", "namespace Shop;\npublic class Desk {\n"
                                  "  public object Make() { return new Till(); }\n}\n");
    settle();
    const auto till = nodes("Till");
    const auto desk = nodes("Desk");
    ASSERT_EQ(till.size(), 2U);
    ASSERT_EQ(desk.size(), 1U);
    auto all = till;
    all.push_back(desk.front());
    EXPECT_EQ(indexer::unproven_together(*snap_, all), desk);
    EXPECT_EQ(indexer::unproven_together(*snap_, std::span(till).first(1)).size(), 1U);
}

TEST_F(WholeSets, ASetFillsUpAlongTheWalk) {
    // `both` can mean either overload of `up`, and only the walk from `low` reaches them, one a
    // hop later than the other.
    spit(repo() / "walk/Walk.java",
         "class Walk {\n  int low() { return 1; }\n  int mid() { return low(); }\n"
         "  int up(int n) { return low(); }\n  int up(String s) { return mid(); }\n"
         "  int both(Walk w) { return w.up(other()); }\n}\n");
    settle();
    EXPECT_EQ(proven(impact(nodes("Walk.low"))),
              (Names{"Walk.both 3/2", "Walk.mid 1", "Walk.up 1", "Walk.up 2"}));
    EXPECT_EQ(impact(nodes("Walk.low"), 2).uncertain, 1U) << "it is a hop past the depth";
}

TEST_F(WholeSets, TheClausesOfAFunctionReachItsTests) {
    spit(repo() / "ex/lib/price.ex",
         "defmodule Price do\n  def label(:free), do: \"free\"\n  def label(n), do: n\nend\n");
    spit(repo() / "ex/test/price_test.exs",
         "defmodule PriceTest do\n  use ExUnit.Case\n  test \"says so\" do\n"
         "    assert Price.label(:free) == \"free\"\n  end\nend\n");
    settle();
    const auto clauses = nodes("Price.label");
    ASSERT_EQ(clauses.size(), 2U);
    EXPECT_EQ(impact(clauses).proven_tests, Names{"ex/test/price_test.exs"});
    const auto affected = indexer::affected_tests(*snap_, clauses, repo(), {});
    EXPECT_EQ(affected.sure, Names{"ex/test/price_test.exs"});
}

TEST_F(WholeSets, TheyAreTheSameFromACheckpoint) {
    spit(repo() / "row/row.cpp",
         "struct Row {\n  int& cellAt(int i);\n  const int& cellAt(int i) const;\n};\n"
         "int readCell(Row& r) { return r.cellAt(1); }\n");
    settle();
    ASSERT_TRUE(index_->checkpoint().has_value());
    index_ = open();
    index_->load_answers();
    snap_ = index_->settle().snapshot;
    const auto seeds = nodes("Row::cellAt");
    ASSERT_EQ(seeds.size(), 2U);
    const auto im = impact(seeds);
    EXPECT_EQ(proven(im), Names{"readCell 1/2"}) << im.uncertain << " uncertain";
}

} // namespace
} // namespace ulsp::test
