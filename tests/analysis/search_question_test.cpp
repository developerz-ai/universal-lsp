// A question in words is answered by the definition that does what it asks, not
// by one that is named like one of its words: least of all by a key of a data
// file, or by vendored code, unless the question names the file.
#include "analysis/index/symbol_table.hpp"
#include "analysis/index/vendored.hpp"
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"
#include "search/question.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

class SearchQuestion : public testing::Test {
protected:
    SearchQuestion() {
        const std::map<std::string, std::string> files{
            {"src/mail/table.rs",
             "pub struct MailTable;\n\nimpl MailTable {\n"
             "    /// Drops every letter waiting for longer than its lifetime.\n"
             "    pub fn drop_stale(&mut self) {}\n\n    pub fn get(&self) {}\n}\n"},
            {"src/config.rs", "pub struct Settings;\n\nimpl Settings {\n"
                              "    pub fn table(&self) {}\n    pub fn mail(&self) {}\n}\n"},
            {"src/walk.rs", "fn skip_hidden() {}\nfn write_padded() {}\nfn walk() {}\n"
                            "fn find() {}\nfn then() {}\n"},
            {"config/example.yaml", "servers:\n  table:\n    max: 4\n  mail:\n    stale: 3\n"},
            {"openapi.yaml", "paths:\n  table:\n    letters: 1\n"},
            {"third_party/himail/table.c", "void drop_stale_letters(void) {}\n"},
            {"src/letter_box.py", "class LetterBox:\n    \"\"\"Kept locked overnight.\"\"\"\n    "
                                  "letter = None\n    box = None\n\n\n"
                                  "class Parcel:\n    letter = None\n    mail_box = None\n"},
            {"src/cfg.py",
             "def load_cfg_remote_registry_plugins():\n"
             "    \"\"\"Reads it once.\"\"\"\n    ask()\n    keep()\n    tell()\n\n\n"
             "def read_remote_registry():\n"
             "    \"\"\"Load the cfg of plugins.\"\"\"\n    ask()\n    keep()\n    tell()\n"},
            {"docs/box.md", "# Box\n\n## Letter box\n"},
        };
        test::load(graph_, files);
        for (const auto& [path, text] : files) {
            const auto id = graph_.resolver().find(path);
            if (id) {
                table_.add_file(path, graph_.resolver().surface(*id), text);
            }
        }
    }

    std::vector<std::string> ask(const std::string& question, std::size_t limit = 3) const {
        const search::SymbolSearch search(table_);
        std::vector<std::string> out;
        for (const auto& hit : search.search(question, {.limit = limit, .focus_path = {}})) {
            out.push_back(std::string(table_.path(hit.row)) + ":" +
                          std::string(table_.name(hit.row)));
        }
        return out;
    }

    std::string first(const std::string& question) const {
        const auto hits = ask(question, 1);
        return hits.empty() ? "" : hits.front();
    }

    graph::CodeGraph graph_{parse::LanguageRegistry::builtin()};
    index::SymbolTable table_;
};

TEST_F(SearchQuestion, IsAnsweredByWhatDoesIt) {
    EXPECT_EQ(first("how are mail table letters dropped when stale"),
              "src/mail/table.rs:drop_stale");
    for (const auto& hit : ask("how are mail table letters dropped when stale")) {
        EXPECT_FALSE(hit.starts_with("config/") || hit.starts_with("openapi")) << hit;
    }
}

TEST_F(SearchQuestion, AWordMeetsItsOtherInflections) {
    EXPECT_EQ(first("how are hidden files skipped"), "src/walk.rs:skip_hidden");
    EXPECT_EQ(first("where is the padding of a value written"), "src/walk.rs:write_padded");
}

TEST_F(SearchQuestion, ADataKeyLeadsOnlyWhenItsFileIsNamed) {
    EXPECT_EQ(first("which table letters does the openapi file have"), "openapi.yaml:letters");
    EXPECT_EQ(first("config/example.yaml:table"), "config/example.yaml:table");
}

TEST_F(SearchQuestion, VendoredCodeLeadsOnlyWhenItIsNamed) {
    EXPECT_EQ(first("how does himail drop stale letters"),
              "third_party/himail/table.c:drop_stale_letters");
}

// Written apart, in any casing, it is still that name; its fields do not come first.
TEST_F(SearchQuestion, WordsThatSpellANameTogetherAreThatName) {
    for (const auto* asked : {"letter box", "Letter Box", "letter box?", "find the letter box",
                              "where is the letter box emptied"}) {
        EXPECT_EQ(first(asked), "src/letter_box.py:LetterBox") << asked;
    }
    EXPECT_EQ(first("mail table"), "src/mail/table.rs:MailTable");
    EXPECT_EQ(first("skip hidden"), "src/walk.rs:skip_hidden");
    const search::SymbolSearch search(table_);
    EXPECT_EQ(search.joined(search.read("mail box")).size(), 1U);
    EXPECT_TRUE(search.joined(search.read("how is the mail box of a parcel kept")).empty())
        << "in a longer question a field called like two of its words is chance";
}

// Two words that are no two names are what the question is about.
TEST_F(SearchQuestion, TwoWordsAreATopicUnlessEachNamesCode) {
    const search::SymbolSearch search(table_);
    EXPECT_TRUE(search.read("stale letters").question);
    EXPECT_FALSE(search.read("walk table").question);
    EXPECT_FALSE(search.read("walk").question);
    EXPECT_FALSE(search.read("drop_stale walk").question);
    EXPECT_FALSE(search.read("let bo").question) << "no words: a name begun, as an editor sends it";
    EXPECT_EQ(first("stale letters"), "src/mail/table.rs:drop_stale");
}

// How a name holds one that is typed orders names. In a question what counts is how much of it a
// definition answers, and a name in it that only starts another is no less of an answer.
TEST_F(SearchQuestion, ANameInAQuestionTakesNothingFromAnAnswer) {
    EXPECT_EQ(ask("how does load_cfg read the remote registry of plugins"),
              (std::vector<std::string>{"src/cfg.py:load_cfg_remote_registry_plugins",
                                        "src/cfg.py:read_remote_registry"}));
}

// `(Node, Deno, Bun)`: three examples of one thing, which a definition called like one of them
// is no better an answer for.
TEST(QuestionLists, TheWordsOfAListCountAsOne) {
    using Listed = std::vector<std::pair<std::string, std::size_t>>;
    EXPECT_EQ(search::listed("which runtime is it (Node, Deno, Cloudflare Workers)"),
              (Listed{{"nod", 3}, {"deno", 3}, {"cloudflar", 3}, {"worker", 3}}));
    EXPECT_EQ(search::listed("tells the runtime: Node, Deno or Bun?"),
              (Listed{{"nod", 3}, {"deno", 3}, {"bun", 3}}));
    EXPECT_EQ(search::listed("is a file moved, copied, or linked by it"),
              (Listed{{"mov", 3}, {"copi", 3}, {"link", 3}}));
    for (const auto* none :
         {"", ",", ",,,", "open, close", "how are open and close and read made",
          "when it is full, what happens to the rest of it, and who is told", "parse(a, b)"}) {
        EXPECT_TRUE(search::listed(none).empty()) << none;
    }
}

TEST_F(SearchQuestion, WhatStandsBesideCodeComesAfterIt) {
    const auto hits = ask("box", 10);
    ASSERT_FALSE(hits.empty());
    const auto heading = std::ranges::find(hits, "docs/box.md:Box");
    EXPECT_NE(heading, hits.end());
    EXPECT_LT(std::ranges::find(hits, "src/letter_box.py:LetterBox"), heading);
}

TEST_F(SearchQuestion, KnowsWhatIsNotHere) {
    const search::SymbolSearch search(table_);
    const auto unknown = [&](const char* asked) { return search.unknown(search.read(asked)); };
    for (const auto* asked :
         {"asdf qwer", "zxcv", "a", "the of", "how does the flurb gronk", "arcel"}) {
        EXPECT_TRUE(unknown(asked).all) << asked;
    }
    // Its name, a word of it, a part of one, a word of its comment, a slip of the keyboard.
    for (const auto* asked :
         {"walk", "stale", "lett", "overnight", "skip_hiden", "LeterBox", "find"}) {
        EXPECT_FALSE(unknown(asked).all) << asked;
        EXPECT_TRUE(unknown(asked).words.empty()) << asked;
    }
    const auto some = unknown("how are stale flurbs dropped");
    EXPECT_FALSE(some.all);
    EXPECT_EQ(some.words, std::vector<std::string>{"flurbs"});
}

// A bag of names is not a question.
TEST_F(SearchQuestion, ANameAskedForByItselfIsFound) {
    EXPECT_EQ(first("table"), "src/config.rs:table");
    EXPECT_EQ(first("drop_stale"), "src/mail/table.rs:drop_stale");
}

// `find` and `then` are left out of a question; alone they are what is asked for.
TEST_F(SearchQuestion, AWordAQuestionLeavesOutIsStillAName) {
    EXPECT_EQ(first("find"), "src/walk.rs:find");
    EXPECT_EQ(ask("find then", 2),
              (std::vector<std::string>{"src/walk.rs:find", "src/walk.rs:then"}));
}

// PHP writes a backslash in the name and in what is asked.
TEST(SearchQualified, ABackslashSeparatesTheNamesOfAPath) {
    const std::map<std::string, std::string> files{
        {"a/Cart.php", "<?php\nnamespace Store;\nclass Cart {}\n"},
        {"b/Cart.php", "<?php\nnamespace Shop;\nclass Cart {}\n"},
    };
    graph::CodeGraph graph{parse::LanguageRegistry::builtin()};
    test::load(graph, files);
    index::SymbolTable table;
    for (const auto& [path, text] : files) {
        table.add_file(path, graph.resolver().surface(*graph.resolver().find(path)), text);
    }
    const search::SymbolSearch search(table);
    const auto hits = search.search("Shop\\Cart", {.limit = 1, .focus_path = {}});
    ASSERT_FALSE(hits.empty());
    EXPECT_EQ(table.path(hits.front().row), "b/Cart.php");
}

TEST(VendoredDirectory, IsThePartOfThePathThatIsSomeoneElses) {
    using index::vendored_directory;
    EXPECT_EQ(vendored_directory("lib/third_party/zlib/inflate.c"), "third_party/zlib");
    EXPECT_EQ(vendored_directory("vendor/a.rb"), "vendor");
    EXPECT_EQ(vendored_directory("src/api/generated/client.ts"), "generated");
    EXPECT_EQ(vendored_directory("src/vendor.c"), "");
    EXPECT_EQ(vendored_directory("build"), "");
    EXPECT_EQ(vendored_directory(""), "");
}

} // namespace
