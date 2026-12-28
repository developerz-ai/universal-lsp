// While files wait to be indexed nobody knows that a name is not there, or that a list has
// everything: no tool answers `ok` or `not_found` then (docs/engine/mcp.md, "The index behind
// the tools"). Every tool the server registers is asked, so a new one has to be put here.
// The background's slot is held, so what a call does not need stays pending for the test.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <set>

namespace {

using ulsp::test::McpFixture;

class EngineMcpUnfinished : public McpFixture {
protected:
    EngineMcpUnfinished() {
        tune_host_ = [](ulsp::session::HostOptions& host) {
            host.integrate_all_below = 0; // any backlog is bulk work
        };
    }

    /// A repository nobody has indexed, and nobody is about to.
    void start_cold() {
        start(false);
        while (auto slot = registry_->options().host.slots->try_take()) {
            held_.push_back(std::move(*slot));
        }
    }

    void finish() {
        held_.clear();
        warm();
    }

    std::vector<std::string> registered() {
        const auto doc = ulsp::rpc::JsonDoc::parse(request("tools/list", "{}"));
        std::vector<std::string> out;
        for (const auto& tool : doc.root().require("result").require("tools").elements()) {
            out.emplace_back(tool.require("name").as_string());
        }
        return out;
    }

    static std::string line(const std::string& text, std::string_view key) {
        const auto at = ("\n" + text).find("\n" + std::string(key) + ": ");
        return at == std::string::npos ? "" : text.substr(at, text.find('\n', at) - at);
    }

    /// The background's, of the registry, which outlives this test's use of them.
    std::vector<ulsp::session::IndexSlots::Slot> held_;
};

/// Of each tool: a question with an answer here, and ones that find nothing.
const std::map<std::string, std::vector<std::string>>& questions() {
    static const std::map<std::string, std::vector<std::string>> all{
        {"explore", {R"({"query":"parseConfig"})", R"({"query":"zzqqxx"})"}},
        {"search",
         {R"({"query":"parseConfig"})", R"({"query":"zzqqxx"})",
          R"({"query":"parseConfig","path":"go"})", R"({"query":"zzqqxx","federated":true})"}},
        {"symbol",
         {R"({"handle":"parseConfig"})", R"({"handle":"zzqqxx"})", R"({"file":"src/config.ts"})"}},
        {"relations",
         {R"({"handle":"parseConfig"})", R"({"handle":"defaults","direction":"tests"})",
          R"({"handle":"zzqqxx"})"}},
        {"impact",
         {R"({"handles":["src/config.ts:parseConfig"]})", R"({"handles":["zzqqxx"]})",
          R"({"files_ranges":["go/main.go"]})"}},
        {"path", {R"({"from":"main","to":"defaults"})", R"({"from":"greet","to":"zzqqxx"})"}},
        {"map",
         {"{}", R"({"mode":"architecture"})", R"({"mode":"file_tree"})",
          R"({"mode":"unreferenced"})", R"({"mode":"file_tree","focus":["go"]})"}},
        {"structural_search",
         {R"j({"pattern":"parseConfig($X)","lang":"typescript"})j",
          R"j({"pattern":"greet($X)","lang":"go","paths":["go"]})j"}},
        {"settle", {R"({"timeout_ms":50})"}},
        {"edit_symbol",
         {R"({"handle":"src/log.ts:restart","op":"delete"})",
          R"({"handle":"zzqqxx","op":"delete"})"}},
        {"rename",
         {R"({"handle":"src/log.ts:restart","new_name":"again"})",
          R"({"handle":"zzqqxx","new_name":"again"})"}},
        {"changes_since", {R"({"epoch":0})", R"({"epoch":99})"}},
        {"trace_to_symbols",
         {R"({"trace":"  File \"pkg/service.py\", line 6, in serve\n"})",
          R"({"trace":"no frames here"})"}},
    };
    return all;
}

TEST_F(EngineMcpUnfinished, NoToolAnswersOfAnUnfinishedIndexAsOfAWholeOne) {
    start_cold();
    std::set<std::string> asked;
    for (const auto& tool : registered()) {
        if (tool == "status") { // it says how far each workspace is, and answers nothing else
            EXPECT_NE(call(tool).text.find("indexing"), std::string::npos);
            continue;
        }
        const auto found = questions().find(tool);
        if (found == questions().end()) {
            ADD_FAILURE() << tool << " is new: add a question for it";
            continue;
        }
        for (const auto& arguments : found->second) {
            const auto r = call(tool, arguments);
            const std::string what = tool + " " + arguments + "\n" + r.text;
            EXPECT_FALSE(r.is_error) << what;
            const auto status = line(r.text, "status");
            EXPECT_NE(status, "status: ok") << what;
            EXPECT_NE(status, "status: not_found") << what;
            EXPECT_NE(line(r.text, "index").find("pending "), std::string::npos) << what;
            EXPECT_EQ(line(r.text, "index").find("pending 0 "), std::string::npos)
                << "nothing was pending, so nothing was tested: " << what;
            EXPECT_TRUE(line(r.text, "summary").find("not indexed yet") != std::string::npos ||
                        line(r.text, "summary").find("cut short") != std::string::npos)
                << what;
            const auto next = r.next();
            ASSERT_FALSE(next.empty()) << what;
            EXPECT_EQ(next.front().tool, "settle") << what;
            if (status == "status: partial") {
                EXPECT_EQ(line(r.text, "retry_after"), "retry_after: 1s") << what;
            }
        }
    }
}

// "Nothing here is spelled like it" of an index that has read nothing sends an agent away from a
// name that is there: it says how much is still to be read, and offers the same question again.
TEST_F(EngineMcpUnfinished, ANameThatIsNotFoundYetMayBeInAFileStillToBeRead) {
    start_cold();
    for (const auto& [tool, argument] : {std::pair{"symbol", "handle"}, {"explore", "query"}}) {
        const auto r = call(tool, std::string("{\"") + argument + R"(":"zzqqxx"})");
        EXPECT_EQ(r.text.find("Nothing here is spelled like it"), std::string::npos) << r.text;
        EXPECT_EQ(r.text.find("not indexed.\n"), std::string::npos) << r.text;
        EXPECT_NE(r.text.find("still to be read"), std::string::npos) << r.text;
        const auto next = r.next();
        ASSERT_EQ(next.size(), 2U) << r.text;
        EXPECT_EQ(next[0].tool, "settle") << r.text;
        EXPECT_EQ(next[1].tool, tool) << r.text;
        EXPECT_NE(next[1].arguments.find("zzqqxx"), std::string::npos) << r.text;
    }
    finish();
    EXPECT_NE(call("symbol", R"({"handle":"zzqqxx"})").text.find("Nothing here is spelled like it"),
              std::string::npos);
}

// The same question is the same call: asked without its bounds it has another answer.
TEST_F(EngineMcpUnfinished, TheCallToMakeAgainKeepsItsOptions) {
    start_cold();
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"explore", R"({"query":"zzqqxx","max_files":1,"budget_chars":2500,"dedup":true})"},
             {"symbol", R"({"handle":"zzqqxx"})"},
             {"search", R"({"query":"zzqqxx","kind":"class","lang":"go","path":"go","limit":3})"},
         }) {
        const auto r = call(tool, arguments);
        const auto next = r.next();
        ASSERT_EQ(next.size(), 2U) << r.text;
        EXPECT_EQ(next[0].tool, "settle") << r.text;
        EXPECT_EQ(next[1].tool + next[1].arguments, tool + " " + arguments) << r.text;
    }
}

// What is near the name so far is no answer yet: the question comes first, and then the near one.
TEST_F(EngineMcpUnfinished, AskingAgainComesBeforeTheNearestName) {
    start_cold();
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"search", R"({"query":"parseConfig","kind":"class","limit":3})"},
             {"symbol", R"({"handle":"parseConfg"})"},
         }) {
        const auto r = call(tool, arguments);
        const auto next = r.next();
        ASSERT_EQ(next.size(), 3U) << r.text;
        EXPECT_EQ(next[0].tool, "settle") << r.text;
        EXPECT_EQ(next[1].tool + next[1].arguments, tool + " " + arguments) << r.text;
        EXPECT_EQ(next[2].tool, "symbol") << r.text;
        EXPECT_NE(next[2].arguments.find('#'), std::string::npos) << r.text;
    }
}

// The first ten of thousands by path are dotfiles: they tell nobody whether his file is among them.
TEST_F(EngineMcpUnfinished, FilesNotReadAreNamedOnlyWhenAllOfThemAre) {
    for (int i = 0; i < 20; ++i) {
        ulsp::test::spit(repo() / ("more_" + std::to_string(i) + ".py"), "x = 1\n");
    }
    start_cold();
    call("search", R"({"query":"zzqqxx"})"); // opens the workspace, which may take 50 ms alone
    const auto r = call("settle", R"({"timeout_ms":50})");
    EXPECT_NE(line(r.text, "summary").find("cut short"), std::string::npos) << r.text;
    EXPECT_EQ(r.text.find("not in this answer"), std::string::npos) << r.text;
    EXPECT_NE(line(r.text, "index").find("pending "), std::string::npos) << r.text;
}

TEST_F(EngineMcpUnfinished, TheSameQuestionIsAnsweredWholeOnceNothingIsPending) {
    start_cold();
    const std::string impact = R"({"handles":["src/config.ts:defaults"]})";
    EXPECT_EQ(line(call("impact", impact).text, "status"), "status: partial");
    finish();
    const auto whole = call("impact", impact);
    EXPECT_EQ(line(whole.text, "status"), "status: ok") << whole.text;
    EXPECT_EQ(whole.text.find("not indexed yet"), std::string::npos) << whole.text;
    EXPECT_EQ(line(call("search", R"({"query":"zzqqxx"})").text, "status"), "status: not_found");
}

// allow_heuristic says that a guess is right. What a file that nobody read has is no guess.
TEST_F(EngineMcpUnfinished, NoRenameIsWrittenWhileAFileMayUseTheName) {
    start_cold();
    const auto before = ulsp::test::slurp(repo() / "src/log.ts");
    const std::string args = R"({"handle":"src/log.ts:restart","new_name":"again",)"
                             R"("allow_heuristic":true,"apply":true})";
    const auto r = call("rename", args);
    EXPECT_EQ(line(r.text, "status"), "status: refused") << r.text;
    EXPECT_NE(r.text.find("not indexed yet"), std::string::npos) << r.text;
    ASSERT_FALSE(r.next().empty()) << r.text;
    EXPECT_EQ(r.next().front().tool, "settle") << r.text;
    EXPECT_EQ(ulsp::test::slurp(repo() / "src/log.ts"), before);
    finish();
    EXPECT_EQ(line(call("rename", args).text, "status"), "status: applied");
}

// `[affected] outside` names a test file that is not read yet: that is no typo in the settings.
TEST_F(EngineMcpUnfinished, ATestThatTheSettingsNameMayStillBePending) {
    ulsp::test::spit(repo() / "ulsp.toml", "[affected]\noutside = [\"late/test_late.py\"]\n");
    ulsp::test::spit(repo() / "late/test_late.py", "def test_late():\n    assert True\n");
    start_cold();
    const std::string args = R"({"handles":["src/config.ts:defaults"],"list":"tests"})";
    const auto r = call("impact", args);
    EXPECT_EQ(line(r.text, "status"), "status: partial") << r.text;
    EXPECT_EQ(r.text.find("matches no test file"), std::string::npos) << r.text;
    finish();
    EXPECT_EQ(line(call("impact", args).text, "status"), "status: ok");
}

// A handle that names its file (`path:name`) names what has to be indexed: its directories
// are no words, which half of the repository would match.
TEST_F(EngineMcpUnfinished, TheFileASymbolIsNamedInIsIndexedFirst) {
    for (int i = 0; i < 60; ++i) { // more than a call indexes, each with a word of the path
        ulsp::test::spit(repo() / ("a" + std::to_string(i) + "_text.py"), "deep = 'nested text'\n");
    }
    ulsp::test::spit(repo() / "deep/nested/text.py", "def slug():\n    return 1\n");
    start_cold();
    const auto r = call("symbol", R"({"handle":"deep/nested/text.py:slug"})");
    EXPECT_NE(r.text.find("function slug (deep/nested/text.py:1"), std::string::npos) << r.text;
}

// The first question about a big repository is about one of its names, and what is asked for
// is its definition: not only the many files that use it, which are nearer to the root.
TEST_F(EngineMcpUnfinished, TheFirstAnswerHasTheDefinitionOfWhatItIsAskedFor) {
    for (int i = 0; i < 200; ++i) {
        ulsp::test::spit(repo() / ("u" + std::to_string(i) + ".py"),
                         "from shop import RowSet\n\nrows = RowSet()\n");
    }
    ulsp::test::spit(repo() / "shop/storage/backends/tables/reading.py",
                     "class RowSet:\n    def first(self):\n        return None\n");
    start_cold();
    const auto r = call("explore", R"({"query":"RowSet"})");
    EXPECT_EQ(line(r.text, "status"), "status: partial") << r.text;
    EXPECT_NE(r.text.find("shop/storage/backends/tables/reading.py:1"), std::string::npos)
        << r.text;
}

// Nothing says that no use is left while files with uses may be waiting.
TEST_F(EngineMcpUnfinished, NoDefinitionIsDeletedOnTheWordOfAnUnfinishedIndex) {
    ulsp::test::spit(repo() / "pkg/lone.py", "def lone():\n    return 1\n");
    start_cold();
    const std::string before = ulsp::test::slurp(repo() / "pkg/lone.py");
    const std::string remove = R"({"handle":"pkg/lone.py:lone","op":"delete","apply":true})";
    const auto r = call("edit_symbol", remove);
    EXPECT_EQ(line(r.text, "status"), "status: refused") << r.text;
    EXPECT_EQ(ulsp::test::slurp(repo() / "pkg/lone.py"), before);
    finish();
    EXPECT_EQ(line(call("edit_symbol", remove).text, "status"), "status: applied");
}

// A file saved a moment ago is indexed and is read once more two seconds later: until then no
// stat proves what it holds (Workspace::look_again). That is nothing pending. A scan opens the
// file, so a zero is no guess, and a write since then is an event the next call takes in. Were
// it pending, each first answer after a save would be `partial` for two seconds.
class EngineMcpSavedAMomentAgo : public McpFixture {
protected:
    std::ptrdiff_t waiting() {
        const auto status = session_->workspace("").latest()->status();
        return status.signatures ? std::ranges::count(*status.signatures, 0U) : -1;
    }
};

TEST_F(EngineMcpSavedAMomentAgo, AFileThatWaitsForItsSecondLookIsNotPending) {
    start(); // its clock stands still: what is written from here on has just been saved
    write_file("pkg/fresh.py", "def fresh():\n    return 1\n");
    const auto found = call("relations", R"({"handle":"pkg/fresh.py:fresh"})");
    EXPECT_NE(found.text.find("status: ok\n"), std::string::npos) << found.text;
    EXPECT_NE(found.text.find("unexplained: none found"), std::string::npos) << found.text;
    ASSERT_GT(waiting(), 0) << "or this shows nothing";
    const auto absent = call("search", R"({"query":"zzqqxx"})");
    EXPECT_NE(absent.text.find("status: not_found\n"), std::string::npos) << absent.text;

    write_file("pkg/user.py", "def user(plugin):\n    return plugin.fresh()\n");
    const auto used = call("relations", R"({"handle":"pkg/fresh.py:fresh"})");
    EXPECT_NE(used.text.find("status: ok\n"), std::string::npos) << used.text;
    EXPECT_NE(used.text.find("pkg/user.py"), std::string::npos) << used.text;
}

// The settings on disk are not the ones an answer went by: it says so, not `status` alone
// (docs/engine/config.md). What asked is an agent that may have just broken the file.
class EngineMcpBrokenSettings : public McpFixture {};

TEST_F(EngineMcpBrokenSettings, EveryAnswerNamesWhatIsWrongWithUlspToml) {
    start();
    EXPECT_EQ(call("search", R"({"query":"parseConfig"})").text.find("problem: "),
              std::string::npos);
    write_file("ulsp.toml", "[index]\nexclude = \"dist\"\n");
    for (const auto& [tool, all] : questions()) {
        for (const auto& arguments : all) {
            const auto r = call(tool, arguments);
            EXPECT_NE(r.text.find("ulsp.toml"), std::string::npos)
                << tool << " " << arguments << "\n"
                << r.text;
        }
    }
    const auto r = call("search", R"({"query":"parseConfig"})");
    EXPECT_NE(r.text.find("status: ok\n"), std::string::npos) << "the old settings hold";
    EXPECT_NE(r.text.find("\nproblem: "), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("(fix: "), std::string::npos) << r.text;
    write_file("ulsp.toml", "[index]\nexclude = [\"dist\"]\n");
    const auto mended = call("search", R"({"query":"parseConfig"})");
    EXPECT_EQ(mended.text.find("problem: "), std::string::npos) << mended.text;
}

} // namespace
