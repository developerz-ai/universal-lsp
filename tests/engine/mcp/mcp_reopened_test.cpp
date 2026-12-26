// A container that several files open is answered for all of its places at once, with a handle
// for each, and is written one place at a time (indexer::places_of). And Ruby's two methods of
// one name, `Publish.call` and `Publish#call`.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

class EngineMcpReopened : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "shop/Gemfile", "source 'https://rubygems.org'\n");
        spit(repo() / "shop/app/till.rb",
             "class Till\n  def open\n    Drawer.new\n  end\nend\n\nclass Drawer\nend\n");
        spit(repo() / "shop/app/till/cash.rb", "class Till\n  def count\n    1\n  end\nend\n");
        spit(repo() / "shop/app/till/card.rb", "class Till\n  def swipe\n    2\n  end\nend\n");
        spit(repo() / "shop/app/desk.rb", "class Desk\n  def till\n    Till.new\n  end\nend\n");
        spit(repo() / "bank/Gemfile", "source 'https://rubygems.org'\n");
        spit(repo() / "bank/lib/vault.rb", "class Vault\n  def shut; end\nend\n");
        spit(repo() / "shop/app/vault.rb", "class Vault\n  def look; end\nend\n");
        spit(repo() / "shop/app/vault/door.rb", "class Vault\n  def door; end\nend\n");
        spit(repo() / "shop/app/publish.rb", "class Publish\n"
                                             "  def self.call = new.call\n"
                                             "  def call = 1\n"
                                             "  def self.latest = 2\n"
                                             "end\n");
        start();
    }

    static constexpr std::string_view places = "class Till, opened in 3 places:\n"
                                               "- shop/app/till.rb:1-5 #";
};

TEST_F(EngineMcpReopened, EveryQuestionIsAboutAllPlacesAndListsThem) {
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"symbol", R"({"handle":"Till"})"},
             {"relations", R"({"handle":"Till","direction":"references"})"},
             {"path", R"({"from":"Desk.till","to":"Till","allow_heuristic":true})"},
             {"path", R"({"from":"Till","to":"Drawer","allow_heuristic":true})"}}) {
        const auto answer = call(tool, arguments);
        EXPECT_FALSE(answer.is_error) << answer.text;
        EXPECT_FALSE(has(answer, "status: refused")) << answer.text;
        EXPECT_TRUE(has(answer, places)) << answer.text;
        EXPECT_TRUE(has(answer, "\n- shop/app/till/cash.rb:1-5 #")) << answer.text;
        EXPECT_TRUE(has(answer, "\n- shop/app/till/card.rb:1-5 #")) << answer.text;
        for (const auto& next : answer.next()) {
            const auto followed = call(next.tool, next.arguments);
            EXPECT_FALSE(followed.is_error) << followed.text;
            EXPECT_FALSE(has(followed, "status: refused")) << next.arguments << followed.text;
        }
    }
}

// Its user has an edge to each place, and is one user.
TEST_F(EngineMcpReopened, AUserOfItIsListedOnce) {
    const auto answer = call("relations", R"({"handle":"Till","allow_heuristic":true})");
    const auto user = answer.text.find("method Desk::till (shop/app/desk.rb:2)");
    ASSERT_NE(user, std::string::npos) << answer.text;
    EXPECT_EQ(answer.text.find("method Desk::till", user + 1), std::string::npos) << answer.text;
    const auto symbol = call("symbol", R"({"handle":"Till"})");
    EXPECT_TRUE(has(symbol, "summary: class Till, opened in 3 places")) << symbol.text;
    EXPECT_TRUE(has(symbol, "def swipe")) << "the source of each place\n" << symbol.text;
    const auto counts = symbol.text.find("\ncallers: ");
    ASSERT_NE(counts, std::string::npos) << symbol.text;
    EXPECT_EQ(symbol.text.find("\ncallers: ", counts + 1), std::string::npos) << symbol.text;
}

TEST_F(EngineMcpReopened, ImpactTakesTheClassAsOneChange) {
    const auto answer = call("impact", R"({"handles":["Till"]})");
    EXPECT_TRUE(has(answer, "summary: 1 changed → ")) << answer.text;
    EXPECT_TRUE(has(answer, "changed (1):\n- class Till, opened in 3 places:\n"
                            "  - shop/app/till.rb:1-5 #"))
        << answer.text;
    EXPECT_FALSE(has(answer, "names 3 symbols")) << answer.text;
    // Whether anything is proven to use it is one question.
    const auto zero = answer.text.find("unexplained (changed symbols with no proven dependents):");
    ASSERT_NE(zero, std::string::npos) << answer.text;
    const auto listed = answer.text.find("\n- class Till (", zero);
    ASSERT_NE(listed, std::string::npos) << answer.text;
    EXPECT_EQ(answer.text.find("\n- class Till (", listed + 1), std::string::npos) << answer.text;
}

/// How many lines of `answer` say `what`.
std::size_t lines_with(const ToolCall& answer, std::string_view what) {
    std::size_t lines = 0;
    for (auto at = answer.text.find(what); at != std::string::npos;
         at = answer.text.find(what, at + 1)) {
        ++lines;
    }
    return lines;
}

// The place that is not the first: its own source, and never "nothing uses it".
TEST_F(EngineMcpReopened, AHandleShowsItsPlaceAndTellsOfTheWholeClass) {
    const auto list = call("symbol", R"({"handle":"Till"})").text;
    const auto at = list.find('#', list.find("till/cash.rb:1-5"));
    const auto handle = list.substr(at, list.find('\n', at) - at);
    const auto one = call("symbol", R"({"handle":")" + handle + R"("})");
    EXPECT_TRUE(has(one, "summary: class Till, opened in 3 places, 1 shown")) << one.text;
    EXPECT_TRUE(has(one, "def count")) << one.text;
    EXPECT_FALSE(has(one, "def swipe")) << one.text;
    for (const auto& spec : {handle, std::string("shop/app/till/cash.rb:Till")}) {
        const auto users =
            call("relations", R"({"allow_heuristic":true,"handle":")" + spec + R"("})");
        EXPECT_TRUE(has(users, "opened in 3 places:\n- shop/app/till/cash.rb:1-5 ")) << users.text;
        EXPECT_TRUE(has(users, "method Desk::till (shop/app/desk.rb:2)")) << users.text;
    }
    const auto edited =
        call("edit_symbol", R"({"op":"insert_after","text":"# end","handle":")" + handle + R"("})");
    EXPECT_TRUE(has(edited, "status: preview")) << edited.text;
    EXPECT_TRUE(has(edited, "shop/app/till/cash.rb")) << edited.text;
    EXPECT_FALSE(has(edited, "shop/app/till/card.rb")) << edited.text;
}

// Two apps of one repository. Each choice is a class, however many files open it.
TEST_F(EngineMcpReopened, TheClassOfAnotherPackageIsAnother) {
    for (const std::string tool : {"symbol", "relations"}) {
        const auto answer = call(tool, R"({"handle":"Vault"})");
        EXPECT_TRUE(has(answer, "status: refused\nsummary: \"Vault\" names 2 symbols"))
            << answer.text;
        EXPECT_TRUE(has(answer, ", one of its 2 places, used ")) << answer.text;
        EXPECT_TRUE(has(answer, "- class Vault (bank/lib/vault.rb:1) #")) << answer.text;
        const auto next = answer.next();
        ASSERT_EQ(next.size(), 2U) << answer.text;
        for (const auto& one : next) { // each leads to the whole class it is of
            const auto followed = call(one.tool, one.arguments);
            EXPECT_NE(has(followed, "class Vault, opened in 2 places:\n- shop/app/vault"),
                      has(followed, "class Vault (bank/lib/vault.rb:1"))
                << followed.text;
        }
    }
}

TEST_F(EngineMcpReopened, AWriteAsksForThePlace) {
    const auto before = slurp(repo() / "shop/app/till.rb");
    const auto refused =
        call("edit_symbol", R"({"handle":"Till","op":"insert_after","text":"# end","apply":true})");
    EXPECT_TRUE(has(refused, "status: refused\nsummary: \"Till\" names 3 definitions"))
        << refused.text;
    for (const std::string path : {"till.rb", "till/cash.rb", "till/card.rb"}) {
        EXPECT_TRUE(has(refused, "- class Till (shop/app/" + path + ":1) #")) << refused.text;
    }
    // Each place of both classes, not each class.
    const auto vault = call("edit_symbol", R"({"handle":"Vault","op":"delete","apply":true})");
    EXPECT_TRUE(has(vault, "\"Vault\" names 3 definitions")) << vault.text;
    EXPECT_TRUE(has(vault, "(shop/app/vault/door.rb:1) #")) << vault.text;
    const auto renamed = call("rename", R"({"handle":"Till","new_name":"Counter","apply":true})");
    EXPECT_TRUE(has(renamed, "status: refused")) << renamed.text;
    EXPECT_TRUE(has(renamed, "shop/app/till/card.rb:1")) << renamed.text;
    EXPECT_EQ(slurp(repo() / "shop/app/till.rb"), before);
}

TEST_F(EngineMcpReopened, RubysNotationTellsTwoMethodsOfOneNameApart) {
    const auto of_class = call("symbol", R"({"handle":"Publish.call"})");
    EXPECT_TRUE(has(of_class, "(shop/app/publish.rb:2-2)")) << of_class.text;
    EXPECT_FALSE(has(of_class, "(shop/app/publish.rb:3-3)")) << of_class.text;
    const auto of_instance = call("symbol", R"({"handle":"Publish#call"})");
    EXPECT_TRUE(has(of_instance, "(shop/app/publish.rb:3-3)")) << of_instance.text;
    EXPECT_FALSE(has(of_instance, "(shop/app/publish.rb:2-2)")) << of_instance.text;
    EXPECT_FALSE(has(of_instance, "names no method")) << of_instance.text;

    const auto explored = call("explore", R"({"query":"Publish#call"})");
    EXPECT_TRUE(has(explored, "- `Publish::call` (shop/app/publish.rb:3) — ")) << explored.text;
    EXPECT_FALSE(has(explored, "- `Publish::call` (shop/app/publish.rb:2) — ")) << explored.text;
    // No such method: the class is still found.
    const auto words = call("explore", R"({"query":"Publish#vanished"})");
    EXPECT_TRUE(has(words, "- `Publish` (shop/app/publish.rb:1) — ")) << words.text;
}

TEST_F(EngineMcpReopened, TheOtherMethodAnswersAndSaysSoAndIsNotWritten) {
    constexpr std::string_view note = "\"Publish#latest\" names no method of an instance; this is "
                                      "the class's own, Publish.latest";
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"symbol", R"({"handle":"Publish#latest"})"},
             {"relations", R"({"handle":"Publish#latest"})"},
             {"impact", R"({"handles":["Publish#latest"]})"}}) {
        const auto answer = call(tool, arguments);
        EXPECT_FALSE(has(answer, "status: refused")) << answer.text;
        EXPECT_TRUE(has(answer, note)) << answer.text;
        EXPECT_TRUE(has(answer, "(shop/app/publish.rb:4")) << answer.text;
    }
    const auto before = slurp(repo() / "shop/app/publish.rb");
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"rename", R"({"handle":"Publish#latest","new_name":"newest","apply":true})"},
             {"edit_symbol", R"({"handle":"Publish#latest","op":"delete","apply":true})"}}) {
        const auto refused = call(tool, arguments);
        EXPECT_TRUE(has(refused, "status: refused")) << refused.text;
        EXPECT_TRUE(has(refused, note)) << refused.text;
    }
    EXPECT_EQ(slurp(repo() / "shop/app/publish.rb"), before);
}

// The module around a whole program is opened in every file of it.
class EngineMcpManyPlaces : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        for (int i = 100; i < 160; ++i) {
            const auto n = std::to_string(i);
            // The last place alone has a use that is proven to be of it.
            spit(repo() / "shop/wide" / ("part" + n + ".rb"),
                 "module Wide\n  def self.part" + n + (i == 159 ? " = Wide" : " = 1") + "\nend\n");
        }
        spit(repo() / "shop/desk.rb", "class Desk\nend\n");
        start();
    }
};

TEST_F(EngineMcpManyPlaces, TheFirstAreListedAndTheRestCounted) {
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"symbol", R"({"handle":"Wide"})"},
             {"relations", R"({"handle":"Wide"})"},
             {"path", R"({"from":"Wide","to":"Desk"})"},
             {"impact", R"({"handles":["Wide"]})"}}) {
        const auto answer = call(tool, arguments);
        EXPECT_TRUE(has(answer, "module Wide, opened in 60 places:\n")) << answer.text;
        EXPECT_EQ(lines_with(answer, ".rb:1-3 #"), 20U) << answer.text;
        EXPECT_TRUE(has(answer, "- +40 more\n")) << answer.text;
    }
    const auto impact = call("impact", R"({"handles":["Wide"]})");
    EXPECT_FALSE(has(impact, "no proven dependents")) << impact.text;
}

} // namespace
