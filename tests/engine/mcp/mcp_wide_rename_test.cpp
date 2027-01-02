// A rename whose diff has no room in one answer (render::max_budget_chars): what is not written,
// and why nothing was, stands below the diff and is told whole.
#include "engine/index/queries.hpp"
#include "engine/render/budget.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp/tools/rename_symbol.hpp"
#include "mcp/tools/write_plan.hpp"
#include "mcp_fixture.hpp"

#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class EngineMcpWideRename : public McpFixture {
protected:
    std::string renamed(const std::string& handle, const std::string& now,
                        const std::string& more = "") {
        auto text = call("rename",
                         R"({"handle":")" + handle + R"(","new_name":")" + now + "\"" + more + "}")
                        .text;
        EXPECT_LE(text.size(), render::max_budget_chars);
        EXPECT_EQ(text.find("[truncated: "), std::string::npos) << text;
        return text;
    }

    static std::string calls(const std::string& line) {
        std::string out;
        for (int i = 0; i < 5000; ++i) {
            out += line;
        }
        return out;
    }
};

TEST_F(EngineMcpWideRename, OfManyFilesTellsWhatItLeaves) {
    constexpr std::size_t users = 300;
    spit(repo() / "till.py", "class Till:\n    def shut(self):\n        return 1\n");
    spit(repo() / "gate.py", "def go(t):\n    t.shut()\n");
    for (std::size_t i = 0; i < users; ++i) {
        spit(repo() / ("use/user" + std::to_string(i) + ".py"),
             "from till import Till\n\n\ndef go(t: Till):\n    t.shut()\n");
    }
    start();
    const auto shown = renamed("Till.shut", "lock");
    EXPECT_NE(shown.find("is not proven (1):\n- gate.py:2  t.shut()\nfix: "), std::string::npos)
        << shown;
    std::size_t diffs = 0;
    for (auto at = shown.find("\n--- a/"); at != std::string::npos;
         at = shown.find("\n--- a/", at + 1)) {
        ++diffs;
    }
    EXPECT_GT(diffs, 100U);
    const auto rest = std::to_string(users + 1 - diffs);
    EXPECT_NE(shown.find("\nnot shown, for want of room: " + rest + " edits in " + rest +
                         " files\n- use/user"),
              std::string::npos)
        << shown;

    const auto done = renamed("Till.shut", "lock", R"(,"keep":["gate.py"],"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find("\nkept as they are: 1\n"), std::string::npos) << done;
    EXPECT_NE(slurp(repo() / "use/user299.py").find("t.lock()"), std::string::npos);
    EXPECT_NE(slurp(repo() / "gate.py").find("t.shut()"), std::string::npos);
}

TEST_F(EngineMcpWideRename, OfOneLongFileShowsHowItsDiffBegins) {
    spit(repo() / "a.py", "def shut():\n    return 1\n\n\ndef go():\n" + calls("    shut()\n"));
    spit(repo() / "gate.py", "def go(t):\n    x = \"shut\"\n");
    start();
    const auto shown = renamed("a.py:shut", "lock");
    EXPECT_NE(shown.find("\n-def shut():\n+def lock():\n"), std::string::npos) << shown;
    EXPECT_NE(shown.find("\n[not shown, for want of room: "), std::string::npos) << shown;
    EXPECT_NE(shown.find(R"("new_name":"lock","apply":true})"), std::string::npos) << shown;
}

TEST_F(EngineMcpWideRename, ThatIsRefusedSaysHowToGoOn) {
    spit(repo() / "a.py", "def shut():\n    return 1\n\n\ndef go():\n" + calls("    shut()\n"));
    start();
    const auto done = renamed("a.py:shut", "shut$", R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("\nfix: write a text that parses, then make the call again\n"),
              std::string::npos)
        << done;
}

/// Calls into the tools with a clock and a session of the test's own.
class EngineMcpWideWork : public McpFixture {
protected:
    mcp::ToolEnv env() {
        auto& host = session_->workspace("");
        return {host.latest(), repo(), mcp::Deadline(time_, std::chrono::seconds{8}),
                &asked_,       &host,  {}};
    }

    core::FakeClock time_;
    mcp::SessionState asked_;
};

// It read each of them before it said a word: 65,743 edits of vscode's `URI` took a minute, and
// whoever waits ten seconds never heard of them. What is written is read all the same.
TEST_F(EngineMcpWideWork, APreviewWithoutTimeLeavesFilesForTheApply) {
    constexpr std::size_t many = 120;
    for (std::size_t i = 0; i < many; ++i) {
        spit(repo() / ("wide/m" + std::to_string(100 + i) + ".py"), "def lone():\n    return 1\n");
    }
    start();
    const auto late = env();
    time_.advance(std::chrono::seconds{9});
    mcp::detail::WriteRequest request;
    request.tool = "rename";
    request.target = "lone";
    request.again = {"rename", {{"handle", "\"lone\""}}};
    for (std::uint32_t i = 0; i < late.snap->files().size(); ++i) {
        const auto& path = late.snap->files()[i]->path;
        if (path.starts_with("wide/")) {
            request.files.push_back({i, slurp(repo() / path), {{4, 8, "sole"}}});
        }
    }
    ASSERT_EQ(request.files.size(), many);
    request.files.back().edits = {{4, 8, "1sole("}};
    const auto preview = mcp::detail::commit(late, request);
    EXPECT_EQ(preview.status, "preview") << preview.summary;
    EXPECT_NE(preview.summary.find("120 edits in 120 files planned"), std::string::npos)
        << preview.summary;
    EXPECT_NE(preview.body.find("20 files of these not read with the edits, for the time of this "
                                "answer was up: apply reads each before it writes any\n"),
              std::string::npos)
        << preview.body;
    EXPECT_EQ(mcp::detail::commit(env(), request).status, "refused") << "with time for all";
    request.apply = true;
    EXPECT_EQ(mcp::detail::commit(late, request).status, "refused") << "whatever the time";
    for (const auto& plan : request.files) {
        EXPECT_EQ(slurp(repo() / late.snap->files()[plan.file]->path), plan.before);
    }
}

TEST_F(EngineMcpWideWork, HowMuchItIsIsToldBeforeItIsMade) {
    start();
    std::vector<mcp::detail::RenameSite> sites;
    for (std::uint32_t file = 0; file < 600; ++file) {
        sites.push_back({file, 1, 1, mcp::detail::RenameSite::Kind::proven, {}});
        sites.push_back({file, 9, 2, mcp::detail::RenameSite::Kind::proven, {}});
    }
    sites.back().kind = mcp::detail::RenameSite::Kind::candidate;
    mcp::detail::RenameParams params;
    const render::Call call{"rename", {{"handle", "\"#a1b2c3\""}, {"new_name", "\"Urix\""}}};
    const auto told = [&](const mcp::ToolEnv& env, const render::Call& again) {
        return mcp::detail::before_the_edits(env, params, again, "URI → Urix", sites,
                                             [] { return std::string("- a.ts:2  candidate\n"); });
    };
    EXPECT_FALSE(told(env(), call)) << "there is time to make them";
    const auto late = env();
    time_.advance(std::chrono::seconds{9});
    const auto first = told(late, call);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->status, "partial");
    EXPECT_TRUE(first->summary.starts_with("URI → Urix: 1199 edits in 600 files to make"))
        << first->summary;
    EXPECT_NE(first->body.find("fix: the same call again makes them"), std::string::npos);
    EXPECT_NE(first->body.find("- a.ts:2  candidate\n"), std::string::npos) << first->body;
    EXPECT_EQ(first->next, std::vector{call});
    EXPECT_FALSE(told(late, call)) << "once";
    EXPECT_FALSE(told(late, call.with("allow_heuristic", "true"))) << "of what it is to be";
    EXPECT_TRUE(told(late, call.with("new_name", "\"Other\"")));
    params.apply = true;
    EXPECT_FALSE(told(late, call.with("new_name", "\"Third\""))) << "it is to be written";
}

// It went through all that the search had found, and then said that the search was not at its end.
// That a file was saved since would have been the answer.
TEST_F(EngineMcpWideWork, ASearchThatTookTheTimeIsAnsweredAtOnce) {
    start();
    const auto late = env();
    spit(repo() / "pkg/store.py", "# saved since\n" + slurp(repo() / "pkg/store.py"));
    time_.advance(std::chrono::seconds{9});
    mcp::detail::RenameParams params;
    params.new_name = "make_store";
    const auto rows = indexer::resolve_symbol(*late.snap, "open_store");
    ASSERT_EQ(rows.size(), 1U);
    const auto f = mcp::detail::rename_symbol(late, params, rows.front());
    EXPECT_EQ(f.status, "refused");
    EXPECT_NE(f.summary.find("took all the time of this answer"), std::string::npos) << f.summary;
}

// Each round asked about every use there is, in thousands of files, to find one more definition.
TEST_F(EngineMcpWideWork, ARoundReadsTheFilesThatDefineTheName) {
    constexpr int links = 6;
    std::string chain; // whoever takes the first `add` in finds the next, and no sooner
    for (int i = 0; i < links; ++i) {
        const auto n = std::to_string(i);
        const auto next = std::to_string(i + 1);
        chain += "export class Step" + n + " {\n  add(): void {}\n  one" + n +
                 "(): void {}\n  one" + next + "(): void {}\n}\nexport interface Port" + next +
                 " {\n  add(): void;\n  one" + next + "(): void;\n}\n";
    }
    spit(repo() / "chain.ts", chain);
    for (int i = 0; i < 60; ++i) {
        spit(repo() / ("use" + std::to_string(i) + ".ts"),
             "export function run(x: any) {\n  x.add();\n}\n");
    }
    start();
    const auto read = [&](bool allowed, std::string_view last) {
        auto asked = env();
        std::size_t files = 0;
        asked.session = nullptr;
        asked.reading = [&](std::size_t, std::size_t) { ++files; };
        mcp::detail::RenameParams params;
        params.new_name = "put";
        params.allow_heuristic = allowed;
        const auto rows = indexer::resolve_symbol(*asked.snap, "chain.ts:Step0.add");
        EXPECT_EQ(rows.size(), 1U);
        const auto f = mcp::detail::rename_symbol(asked, params, rows.front());
        EXPECT_EQ(f.status, "preview") << f.summary;
        EXPECT_NE(f.body.find(last), std::string::npos) << f.body;
        return files;
    };
    const auto once = read(false, "x.add()");
    EXPECT_GT(once, 60U);
    EXPECT_LT(read(true, "Port6.add"), 2 * once);
}

// The line that says so stood behind the room, and the cap of the answer cut it: what was left read
// like a whole diff.
TEST(EngineMcpBoundedDiff, SaysThatItGoesOnWithinItsRoom) {
    constexpr std::size_t room = 1000;
    for (const std::size_t line : {std::size_t{10}, std::size_t{40}, room / 2}) {
        SCOPED_TRACE(line);
        std::string diff; // one of its lines ends with the last byte that there is room for
        while (diff.size() < 4 * room) {
            diff += std::string(line - 1, '+') + "\n";
        }
        ASSERT_EQ(diff[room - 1], '\n');
        mcp::detail::BoundedDiff shown(room);
        shown.add("a.py", diff, 1);
        const auto text = shown.text();
        EXPECT_LE(text.size(), room);
        const auto end = text.find("[not shown, for want of room: ");
        ASSERT_NE(end, std::string::npos) << text;
        EXPECT_EQ(text.substr(end),
                  "[not shown, for want of room: " + std::to_string((diff.size() - end) / line) +
                      " lines of this diff]\n");
        EXPECT_EQ(text.substr(0, end), diff.substr(0, end)) << "whole lines of it";
        EXPECT_GT(end, room / 4) << "and many of them";
    }
}

// Three lists of 60 long lines are more than an answer has: each stays, with what it is of.
TEST(EngineMcpBoundedNotes, HaveFewerLinesOfEachList) {
    std::string notes;
    for (const std::string kind : {"candidate uses", "other definitions", "left as they are"}) {
        notes += kind + " (72):\n";
        for (int i = 0; i < 60; ++i) {
            notes += "- a.py:" + std::to_string(i) + "  " + std::string(200, 'x') + "\n";
        }
        notes += "- +12 more\nfix: read those lines\n";
    }
    EXPECT_EQ(mcp::detail::within(notes, notes.size()), notes);
    const auto fewer = mcp::detail::within(notes, 20'000);
    EXPECT_LE(fewer.size(), 20'000U);
    for (const std::string kind : {"candidate uses", "other definitions", "left as they are"}) {
        EXPECT_NE(fewer.find(kind + " (72):\n- a.py:0  "), std::string::npos) << fewer;
    }
    // 30 of 72 lines are left of each.
    std::size_t lists = 0;
    for (auto at = fewer.find("- +42 more\nfix: "); at != std::string::npos;
         at = fewer.find("- +42 more\nfix: ", at + 1)) {
        ++lists;
    }
    EXPECT_EQ(lists, 3U) << fewer;
}

TEST(EngineMcpBoundedNotes, HaveTheNumberOfTwoLinesThatNeitherHasRoom) {
    const std::string line = "- a.py:1  " + std::string(300, 'x') + "\n";
    EXPECT_EQ(mcp::detail::within("uses (2):\n" + line + line + "fix: read them\n", 100),
              "uses (2):\n- +2 more\nfix: read them\n");
}

} // namespace
} // namespace ulsp::test
