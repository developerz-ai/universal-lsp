// A rename whose diff has no room in one answer (render::max_budget_chars): what is not written,
// and why nothing was, stands below the diff and is told whole.
#include "engine/render/budget.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp_fixture.hpp"

#include <cstddef>
#include <string>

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
