#include "index_fixture.hpp"

namespace ulsp::test {
namespace {

TEST_F(IndexFixture, ImportedRecordBaseOwnershipIsStableOnFirstSettle) {
    spit(repo() / "cs/base.cs", "namespace Lib { public record Base(int Id); }\n");
    spit(repo() / "cs/item.cs", "using Lib; public record Item(int Id) : Base(Id);\n");
    spit(repo() / "cs/use.cs", "public class Use { int Get(Item item) => item.Id; }\n");
    auto index = open();
    const auto first = index->settle().snapshot;
    EXPECT_TRUE(indexer::resolve_symbol(*first, "cs/item.cs:Item.Id").empty());
    const auto first_edges = edges(*first);
    EXPECT_NE(first_edges.find("cs/base.cs:Lib.Base.Id"), std::string::npos) << first_edges;
    const auto second = index->settle().snapshot;
    EXPECT_TRUE(indexer::resolve_symbol(*second, "cs/item.cs:Item.Id").empty());
    EXPECT_EQ(first_edges, edges(*second));
}

TEST_F(IndexFixture, CSharpRecordOwnershipSurvivesCheckpointAndBaseEdits) {
    spit(repo() / "cs/base.cs", "public record Base(int Id);\n");
    spit(repo() / "cs/item.cs", "public record Item(int Id) : Base(Id);\n");
    spit(repo() / "cs/use.cs", "public class Use { int Get(Item item) => item.Id; }\n");
    {
        auto cold = open();
        const auto snap = cold->settle().snapshot;
        EXPECT_TRUE(indexer::resolve_symbol(*snap, "cs/item.cs:Item.Id").empty());
        ASSERT_TRUE(cold->checkpoint().has_value());
    }
    auto warm = open();
    warm->load_answers();
    EXPECT_TRUE(indexer::resolve_symbol(*warm->snapshot(), "cs/item.cs:Item.Id").empty());
    spit(repo() / "cs/base.cs", "public record Base(int Other);\n");
    const auto changed = warm->settle().snapshot;
    EXPECT_EQ(indexer::resolve_symbol(*changed, "cs/item.cs:Item.Id").size(), 1U);
    ASSERT_TRUE(warm->checkpoint().has_value());
    warm.reset();
    auto restored = open();
    restored->load_answers();
    EXPECT_EQ(indexer::resolve_symbol(*restored->snapshot(), "cs/item.cs:Item.Id").size(), 1U);
}

TEST(FactsCodec, NestedMemberAliasRetainsOwner) {
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto facts = analysis::extract::extract_file_facts(
                           *cpp, "struct Outer { struct Inner { using type = long; }; };", {})
                           .value();
    ASSERT_EQ(facts.cpp->member_alias_owner.size(), 1U);
    EXPECT_EQ(facts.str(facts.defs.qualified_name[facts.cpp->member_alias_owner[0]]),
              "Outer::Inner");
    EXPECT_EQ(facts.str(facts.cpp->member_alias_target[0]), "long");
}

} // namespace
} // namespace ulsp::test
