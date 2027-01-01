// What a query asks of a file that it names, and which definitions of the file have it.
#include "core/meddle_with_read.hpp"
#include "engine/render/source_block.hpp"
#include "engine/workspace/defaults.hpp"
#include "index/asked_files.hpp"
#include "index/file_answers.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Words = std::vector<std::string>;
using indexer::asked_text;
using indexer::FileAnswers;

const std::vector<std::string> kNoFile;

TEST(AskedText, OfAQuestionWhatIsTypedAsCodeIsLookedForAsItIs) {
    const std::vector<std::string> file{"hierarchy.cpp"};
    const auto text = asked_text(
        "who reads the clients of each caller: hierarchy.cpp:12 incomingCalls tokio-rt-worker "
        "(callHierarchy/outgoingCalls)?",
        file, true);
    EXPECT_EQ(text.exact,
              (Words{"incomingCalls", "tokio-rt-worker", "callHierarchy/outgoingCalls"}));
    EXPECT_EQ(text.words, (Words{"read", "client", "caller"})) << "stems, and no English";
}

TEST(AskedText, OfNamesEachIsLookedForAsItIs) {
    const std::vector<std::string> file{"lib/till.py"};
    EXPECT_EQ(asked_text("./lib/till.py open Till", file, false).exact, (Words{"open", "Till"}));
    EXPECT_EQ(asked_text("lib/till.py:open", file, false).exact, Words{"open"});
    for (const std::string alone : {"lib/till.py", "lib/till.py:12", "lib/till.py:12-40", ""}) {
        const auto text = asked_text(alone, file, false);
        EXPECT_TRUE(text.exact.empty() && text.words.empty()) << alone;
    }
}

TEST(AskedText, WhatIsInQuotesIsOnePhrase) {
    const auto text = asked_text(R"(where is "no such till" said by `open till`)", kNoFile, true);
    EXPECT_EQ(text.exact, (Words{"no such till", "open till"}));
    // A quote that nothing closes is none.
    EXPECT_TRUE(asked_text(R"(where is "no such till)", kNoFile, true).exact.empty());
}

class FileAnswersTest : public IndexFixture {
protected:
    void SetUp() override {
        fs::remove_all(repo());
        spit(repo() / "server.py", "LIMIT = 3\n\n\n"                                  // 1
                                   "# Shuts when 'max_reached' is sent.\n"            // 4
                                   "def shut(peer):\n    return peer\n\n\n"           // 5
                                   "def accept(peer):\n    if peer.id > LIMIT:\n"     // 9
                                   "        peer.send('max_reached: too many')\n"     // 11
                                   "    return peer\n\n\n"                            // 12
                                   "class Desk:\n    # The clerk counts the coins.\n" // 15
                                   "    def clerk(self):\n        total = 1\n"        // 17
                                   "        return total\n\n    def rest(self):\n"    // 19
                                   "        return 2\n");                             // 22
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    FileAnswers answers(const std::string& query) {
        const std::vector<std::uint32_t> files{*snap_->file_index("server.py")};
        return {*snap_, repo(), files, asked_text(query, kNoFile, true)};
    }

    Words names(const std::vector<FileAnswers::Answer>& answers) const {
        Words out;
        for (const auto& answer : answers) {
            out.emplace_back(snap_->symbols().qualified_name(answer.row));
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

// What stands between two paths in quotes was counted as one more, and the 17th was four words.
TEST_F(FileAnswersTest, EachOfManyPathsInQuotesIsOne) {
    std::string query;
    Words paths;
    for (int i = 0; i < 20; ++i) {
        paths.push_back("app/my " + std::to_string(i) + ".py");
        query += "\"" + paths.back() + "\" ";
    }
    Words absent;
    for (const auto& file : indexer::asked_files(*snap_, repo(), query, false).absent) {
        absent.push_back(file.path);
    }
    EXPECT_EQ(absent, paths);
}

// A comment is of the definition under it, and what the code says counts for more.
TEST_F(FileAnswersTest, TheCodeThatWritesANameComesBeforeTheCommentThatDoes) {
    const auto text = answers("max_reached");
    EXPECT_EQ(names(text.best(5)), (Words{"accept", "shut"}));
    EXPECT_EQ(text.lines_of(text.best(5).front().row), std::vector<std::uint32_t>{11});
    ASSERT_TRUE(text.first("max_reached"));
    EXPECT_EQ(text.first("max_reached")->line, 4U);
    EXPECT_FALSE(text.first("max"));
}

// A statement over a definition is not of it, and does not part it from its comment; what an
// attribute has on lines of its own is.
TEST_F(FileAnswersTest, AStatementOverADefinitionIsNotOfIt) {
    spit(repo() / "server.py",
         "import sys\nprint('loose_word')\ndef shut(peer):\n    return peer\n\n\n"
         "# Says kind_word.\nprint('late_word')\ndef accept(peer):\n"
         "    return peer\n\n\n@app.on(\n    'marked_word',\n)\ndef rest():\n"
         "    return 2\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    for (const std::string loose : {"loose_word", "late_word"}) {
        const auto text = answers(loose);
        EXPECT_TRUE(text.best(5).empty()) << loose;
        EXPECT_TRUE(text.first(loose)) << loose;
    }
    EXPECT_EQ(names(answers("kind_word").best(5)), Words{"accept"});
    EXPECT_EQ(names(answers("marked_word").best(5)), Words{"rest"});
}

// Not every line that begins with a bracket or an `@` is an attribute.
TEST_F(FileAnswersTest, AStatementWithTheSignOfAnotherLanguagesAttributeIsNoAttribute) {
    struct Case {
        const char* path;
        const char* text;
    };

    for (const auto& [path, text] :
         {Case{"server.py", "[0]\nprint('loose_word')\ndef shut():\n    return 1\n"},
          Case{"server.py", "-1\nprint('loose_word')\ndef shut():\n    return 1\n"},
          Case{"server.rb", "@count = 1\nputs 'loose_word'\ndef shut\n  1\nend\n"}}) {
        SCOPED_TRACE(text);
        spit(repo() / path, text);
        index_ = open();
        snap_ = index_->settle().snapshot;
        const std::vector<std::uint32_t> files{*snap_->file_index(path)};
        const FileAnswers loose(*snap_, repo(), files, asked_text("loose_word", kNoFile, true));
        EXPECT_TRUE(loose.best(5).empty());
        EXPECT_TRUE(loose.first("loose_word"));
    }
}

TEST_F(FileAnswersTest, OfTwoDefinitionsOnOneLineTheOneThatHasItAnswers) {
    spit(repo() / "server.cpp", "int first() { return 0; } int second() { return needle(); }\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const std::vector<std::uint32_t> files{*snap_->file_index("server.cpp")};
    for (const bool question : {false, true}) { // as it is typed, and by its stem
        const FileAnswers text(*snap_, repo(), files, asked_text("needle", kNoFile, question));
        EXPECT_EQ(names(text.best(5)), Words{"second"});
    }
    // Nor is it none where the line begins in no definition: its share was no number then.
    for (const std::string alone : {"; int second() { return needle(); }\n",
                                    "namespace { int second() { return needle(); } }\n"}) {
        SCOPED_TRACE(alone);
        spit(repo() / "server.cpp", alone);
        index_ = open();
        snap_ = index_->settle().snapshot;
        const std::vector<std::uint32_t> its{*snap_->file_index("server.cpp")};
        const FileAnswers text(*snap_, repo(), its, asked_text("needle", kNoFile, false));
        ASSERT_EQ(text.best(5).size(), 1U);
        EXPECT_EQ(text.best(5).front().share, 1.0);
    }
}

// What stands in no definition is said by the file all the same.
TEST_F(FileAnswersTest, AWordOutsideOfEveryDefinitionIsSaid) {
    spit(repo() / "server.py", "print('robots')\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto text = answers("where are the robots and the flurbs");
    EXPECT_TRUE(text.best(5).empty());
    EXPECT_TRUE(text.said_at("robots").has_value());
    EXPECT_FALSE(text.said_at("flurbs").has_value());
}

// `export` and `const` stand before what the index has of the definition, and its first line was
// nobody's, with the comment over it.
TEST_F(FileAnswersTest, WordsBeforeADefinitionAreOfItsFirstLine) {
    for (const std::string head :
         {"export function clerk() {", "export default async function clerk() {",
          "const clerk = () => {", "export const clerk = (coin = 1) => {"}) {
        spit(repo() / "server.ts", "import { till } from './till';\n\n// Counts the coins.\n" +
                                       head + "\n  return till;\n}\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
        const std::vector<std::uint32_t> files{*snap_->file_index("server.ts")};
        const FileAnswers text(*snap_, repo(), files,
                               asked_text("who counts coins", kNoFile, true));
        EXPECT_EQ(names(text.best(5)), Words{"clerk"}) << head;
        const FileAnswers named(*snap_, repo(), files, asked_text("clerk", kNoFile, false));
        EXPECT_EQ(names(named.best(5)), Words{"clerk"}) << head;
    }
}

// The comments of a page's script are the guest's, and its functions' all the same.
TEST_F(FileAnswersTest, ACommentInAPagesScriptIsOfTheFunctionUnderIt) {
    spit(repo() / "server.vue", "<template><p/></template>\n<script>\n// Counts the coins.\n"
                                "export function clerk() {\n  return 1;\n}\n</script>\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const std::vector<std::uint32_t> files{*snap_->file_index("server.vue")};
    const FileAnswers text(*snap_, repo(), files, asked_text("who counts coins", kNoFile, true));
    EXPECT_EQ(names(text.best(5)), Words{"clerk"});
}

// A local is told of as its function, and a comment in a class as the method it is over.
TEST_F(FileAnswersTest, WhatIsInAFunctionOrOverItIsTheFunctions) {
    EXPECT_EQ(names(answers("where is the total").best(5)), Words{"Desk.clerk"});
    EXPECT_EQ(names(answers("who counts the coins").best(5)), Words{"Desk.clerk"});
    EXPECT_TRUE(answers("where are the flurbs").best(5).empty());
}

TEST_F(FileAnswersTest, ANameThatNoTextHasIsAskedForByItsWords) {
    const auto text = answers("clerkRest");
    EXPECT_EQ(names(text.best(5)).size(), 2U);
    EXPECT_TRUE(text.said_at("clerkRest").has_value());
    EXPECT_FALSE(text.said_at("clerkFlurb").has_value());
}

// Its lines are not those the index knows: nothing is said of whose they are.
TEST_F(FileAnswersTest, AFileThatChangedSinceIsPassedOver) {
    spit(repo() / "server.py", "def other():\n    return 'max_reached'\n");
    const auto text = answers("max_reached");
    EXPECT_TRUE(text.best(5).empty());
    EXPECT_FALSE(text.first("max_reached"));
}

std::atomic<int> chunks{0}; // of files that were read

// A log that somebody writes to is gigabytes by now: that it is not what was indexed its size says,
// and no byte of it is read, for the question or to be shown.
TEST_F(FileAnswersTest, AFileThatOutgrewTheIndexIsNotRead) {
    fs::resize_file(repo() / "server.py", std::uintmax_t{32} << 20);
    chunks = 0;
    core::meddle_with_read = [] { ++chunks; };
    const auto text = answers("max_reached");
    const auto& record = *snap_->files()[*snap_->file_index("server.py")];
    const auto source = render::SourceFile::read(repo(), record);
    core::meddle_with_read = nullptr;
    EXPECT_EQ(chunks, 0);
    EXPECT_TRUE(text.best(5).empty());
    EXPECT_NE(source.state(), render::SourceFile::State::fresh);
}

fs::path growing;

// The look at its size was before that. It is read again, for it was written meanwhile, and no
// limit held then.
TEST_F(FileAnswersTest, AFileThatOutgrowsTheIndexWhileItIsReadIsNotReadAgain) {
    growing = repo() / "server.py";
    const auto before = slurp(growing);
    const auto grow = [] {
        ++chunks;
        fs::resize_file(growing, workspace::max_index_bytes + 1);
    };
    chunks = 0;
    core::meddle_with_read = grow;
    const auto& record = *snap_->files()[*snap_->file_index("server.py")];
    const auto source = render::SourceFile::read(repo(), record);
    EXPECT_EQ(chunks, 1);
    EXPECT_EQ(source.state(), render::SourceFile::State::outgrown);
    EXPECT_TRUE(source.text().empty());
    core::meddle_with_read = nullptr;
    spit(growing, before);
    chunks = 0;
    core::meddle_with_read = grow;
    const auto text = answers("max_reached");
    core::meddle_with_read = nullptr;
    EXPECT_EQ(chunks, 1);
    EXPECT_TRUE(text.best(5).empty());
}

} // namespace
} // namespace ulsp::test
