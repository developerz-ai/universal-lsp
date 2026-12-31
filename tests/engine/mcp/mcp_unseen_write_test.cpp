// A write (`apply`) after a file was saved that no event told of: a mount whose kernel reports
// nothing, a directory beyond the limit of watches. A question answers from what it knows and says
// how fresh that is. What is written on it would leave the new use of a name pointing nowhere.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

class EngineMcpUnseenWrite : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "pkg/lone.py", "def lone():\n    return 1\n");
        start();
    }

    std::string answer(const std::string& tool, const std::string& arguments, bool apply) {
        return call(tool, "{" + arguments + (apply ? R"(,"apply":true})" : "}")).text;
    }

    /// Saved, and the watcher says nothing of it.
    void unseen(const std::string& path, const std::string& text) const {
        spit(repo() / path, text);
    }
};

const std::string kMove = R"("handle":"src/log.ts","new_name":"src/lib/log.ts")";
const std::string kRename = R"("handle":"open_store","new_name":"make_store")";
const std::string kDelete = R"("handle":"lone","op":"delete")";

TEST_F(EngineMcpUnseenWrite, AMoveTakesTheNewImporterAlong) {
    unseen("src/desk.ts", "import { log } from './log';\nlog('desk');\n");
    const auto r = answer("rename", kMove, true);
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_EQ(slurp(repo() / "src/desk.ts"), "import { log } from './lib/log';\nlog('desk');\n");
}

TEST_F(EngineMcpUnseenWrite, AnImporterThatCannotBeFollowedStopsTheMove) {
    unseen("src/desk.ts", "import { log } from '@/log';\n");
    const auto r = answer("rename", kMove, true);
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("- src/desk.ts:1  import { log } from '@/log';\n"), std::string::npos) << r;
    EXPECT_TRUE(ulsp::test::fs::exists(repo() / "src/log.ts"));
}

TEST_F(EngineMcpUnseenWrite, ASymbolIsRenamedInTheNewFileToo) {
    unseen("pkg/late.py", "from pkg.store import open_store\n\nopen_store()\n");
    const auto r = answer("rename", kRename, true);
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_EQ(slurp(repo() / "pkg/late.py"), "from pkg.store import make_store\n\nmake_store()\n");
}

TEST_F(EngineMcpUnseenWrite, ADefinitionThatIsUsedSinceIsNotDeleted) {
    unseen("pkg/late.py", "from pkg.lone import lone\n\nlone()\n");
    const auto r = answer("edit_symbol", kDelete, true);
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("- pkg/late.py:3  lone()"), std::string::npos) << r;
    EXPECT_EQ(slurp(repo() / "pkg/lone.py"), "def lone():\n    return 1\n");
}

// What the caller agreed to is what the preview showed. The new one is shown, and then written.
TEST_F(EngineMcpUnseenWrite, WhatNoPreviewShowedIsShownFirst) {
    struct Case {
        std::string call;
        std::string path; // saved between the two
        std::string before;
        std::string after;
    };

    for (const auto& c :
         {Case{kMove, "src/desk.ts", "import { log } from './log';\nlog('desk');\n",
               "import { log } from './lib/log';\nlog('desk');\n"},
          Case{kRename, "pkg/late.py", "from pkg.store import open_store\n\nopen_store()\n",
               "from pkg.store import make_store\n\nmake_store()\n"}}) {
        const auto preview = answer("rename", c.call, false);
        EXPECT_TRUE(preview.starts_with("status: preview\n")) << preview;
        unseen(c.path, c.before);
        const auto refused = answer("rename", c.call, true);
        EXPECT_TRUE(refused.starts_with("status: refused\n")) << refused;
        EXPECT_NE(refused.find("the project changed since the preview"), std::string::npos)
            << refused;
        const auto first = "+" + c.after.substr(0, c.after.find('\n') + 1);
        EXPECT_NE(refused.find(first), std::string::npos) << refused;
        EXPECT_NE(refused.find(R"("apply":true})"), std::string::npos) << refused;
        EXPECT_EQ(slurp(repo() / c.path), c.before);
        const auto applied = answer("rename", c.call, true);
        EXPECT_TRUE(applied.starts_with("status: applied\n")) << applied;
        EXPECT_EQ(slurp(repo() / c.path), c.after);
        // For the next preview, which asks no disk.
        events_->add(repo(), "", ulsp::watch::WatchEvent::Kind::overflow);
        EXPECT_FALSE(call("settle").is_error);
    }
}

// The preview's edits say the same bytes, and mean something else where the file has them now: its
// other call is the one that goes to the store, or what they are part of is a static method.
TEST_F(EngineMcpUnseenWrite, TheSameBytesInAnotherPlaceAreShownFirst) {
    struct Case {
        std::string tool;
        std::string call;
        std::string before;
        std::string saved;
        std::string after;
        std::string shown; // of the second answer, and not of the first
    };

    const std::string head = "from pkg.store import open_store\n\n\n";
    const auto two = [](const std::string& one, const std::string& other) {
        return "def one(" + one + "):\n    open_store()\n\n\ndef two(" + other +
               "):\n    open_store()\n";
    };
    const std::string gate = "class Gate:\n    def shut(self):\n        return 1\n";
    const std::string fixed =
        "class Gate:\n    @staticmethod\n    def shut(self):\n        return 1\n";
    for (const auto& c :
         {Case{"rename", kRename, head + two("", "open_store"), head + two("open_store", ""),
               "from pkg.store import make_store\n\n\ndef one(open_store):\n    open_store()\n\n\n"
               "def two():\n    make_store()\n",
               " def two():\n-    open_store()\n"},
          Case{"edit_symbol",
               R"("handle":"Gate.shut","op":"replace_body",)"
               R"("text":"def shut(self):\n        return 2")",
               gate, fixed,
               "class Gate:\n    @staticmethod\n    def shut(self):\n        return 2\n",
               "     @staticmethod\n"},
          // Nothing but its place, which the caller has not seen either.
          Case{"rename", kRename, head + "open_store()\n",
               "# saved since\n" + head + "open_store()\n",
               "# saved since\nfrom pkg.store import make_store\n\n\nmake_store()\n",
               " # saved since\n"}}) {
        unseen("pkg/store.py", "def open_store():\n    return 1\n");
        unseen("pkg/late.py", c.before);
        events_->add(repo(), "", ulsp::watch::WatchEvent::Kind::overflow);
        ASSERT_FALSE(call("settle").is_error);
        const auto preview = answer(c.tool, c.call, false);
        EXPECT_TRUE(preview.starts_with("status: preview\n")) << preview;
        EXPECT_EQ(preview.find(c.shown), std::string::npos) << preview;
        unseen("pkg/late.py", c.saved);
        const auto refused = answer(c.tool, c.call, true);
        EXPECT_TRUE(refused.starts_with("status: refused\n")) << refused;
        EXPECT_NE(refused.find("the project changed since the preview"), std::string::npos)
            << refused;
        EXPECT_NE(refused.find(c.shown), std::string::npos) << refused;
        EXPECT_EQ(slurp(repo() / "pkg/late.py"), c.saved);
        const auto applied = answer(c.tool, c.call, true);
        EXPECT_TRUE(applied.starts_with("status: applied\n")) << applied;
        EXPECT_EQ(slurp(repo() / "pkg/late.py"), c.after);
    }
}

// What is saved beside the plan is none of it.
TEST_F(EngineMcpUnseenWrite, AnotherFileMakesItNoOtherPlan) {
    const auto preview = answer("rename", kRename, false);
    EXPECT_TRUE(preview.starts_with("status: preview\n")) << preview;
    unseen("pkg/lone.py", "# saved since\ndef lone():\n    return 1\n");
    const auto r = answer("rename", kRename, true);
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
}

} // namespace
