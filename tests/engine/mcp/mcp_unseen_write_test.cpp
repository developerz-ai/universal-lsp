// A write (`apply`) after a file was saved that no event told of: a mount whose kernel reports
// nothing, a directory beyond the limit of watches. A question answers from what it knows and says
// how fresh that is. What is written on it would leave the new use of a name pointing nowhere.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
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

// As many previews as an agent makes: the 33rd took the place of the first, whose apply then passed
// for a call that had none.
TEST_F(EngineMcpUnseenWrite, APreviewIsKnownHoweverManyCameAfterIt) {
    EXPECT_TRUE(answer("rename", kRename, false).starts_with("status: preview\n"));
    for (int i = 0; i < 40; ++i) {
        const auto other = answer(
            "rename", R"("handle":"lone","new_name":"lone)" + std::to_string(i) + "\"", false);
        EXPECT_TRUE(other.starts_with("status: preview\n")) << other;
    }
    const std::string late = "from pkg.store import open_store\n\nopen_store()\n";
    unseen("pkg/late.py", late);
    const auto refused = answer("rename", kRename, true);
    EXPECT_TRUE(refused.starts_with("status: refused\n")) << refused;
    EXPECT_NE(refused.find("+++ b/pkg/late.py\n"), std::string::npos) << refused;
    EXPECT_EQ(slurp(repo() / "pkg/late.py"), late);
}

// Arguments have no order, and a flag that is not set says nothing.
TEST_F(EngineMcpUnseenWrite, TheSameCallWrittenInAnotherWayIsTheSame) {
    EXPECT_TRUE(answer("rename", kRename, false).starts_with("status: preview\n"));
    const std::string late = "from pkg.store import open_store\n\nopen_store()\n";
    unseen("pkg/late.py", late);
    const auto refused = answer("rename",
                                R"("new_name":"make_store","allow_heuristic":false,)"
                                R"("handle":"open_store")",
                                true);
    EXPECT_TRUE(refused.starts_with("status: refused\n")) << refused;
    EXPECT_EQ(slurp(repo() / "pkg/late.py"), late);
}

// The refusal lists the uses and shows no diff: what it would have been is no preview.
TEST_F(EngineMcpUnseenWrite, ARefusalWithoutADiffShowsNothing) {
    const auto preview = answer("edit_symbol", R"("handle":"open_store","op":"delete")", false);
    EXPECT_NE(preview.find("so apply is refused"), std::string::npos) << preview;
    unseen("pkg/store.py", "def open_store():\n    ring('bell')\n    return 1\n");
    const auto listed = answer("edit_symbol", R"("handle":"open_store","op":"delete")", true);
    EXPECT_NE(listed.find(" would be left behind; nothing was written"), std::string::npos)
        << listed;
    const std::string kept = R"("handle":"open_store","op":"delete","keep":["pkg/service.py"])";
    const auto shown = answer("edit_symbol", kept, true);
    EXPECT_TRUE(shown.starts_with("status: refused\n")) << shown;
    EXPECT_NE(shown.find("-    ring('bell')\n"), std::string::npos) << shown;
    EXPECT_NE(slurp(repo() / "pkg/store.py").find("ring('bell')"), std::string::npos);
    const auto applied = answer("edit_symbol", kept, true);
    EXPECT_TRUE(applied.starts_with("status: applied\n")) << applied;
    EXPECT_EQ(slurp(repo() / "pkg/store.py").find("ring('bell')"), std::string::npos);
}

// A client that heard no answer sends the call again. What it was shown is written by then, and
// would be a second time.
TEST_F(EngineMcpUnseenWrite, WhatIsWrittenIsNotWrittenTwiceOnOnePreview) {
    const std::string insert =
        R"j("handle":"lone","op":"insert_after","text":"\n\ndef two():\n    return 2")j";
    EXPECT_TRUE(answer("edit_symbol", insert, false).starts_with("status: preview\n"));
    EXPECT_TRUE(answer("edit_symbol", insert, true).starts_with("status: applied\n"));
    const std::string once = "def lone():\n    return 1\n\n\ndef two():\n    return 2\n";
    EXPECT_EQ(slurp(repo() / "pkg/lone.py"), once);
    const auto again = answer("edit_symbol", insert, true);
    EXPECT_TRUE(again.starts_with("status: refused\n")) << again;
    EXPECT_EQ(slurp(repo() / "pkg/lone.py"), once);
}

// The same again with no preview: by then the name is that of another method, whose own ends so,
// and it was renamed too. That one is named and shown before it is written.
TEST_F(EngineMcpUnseenWrite, WhatANameIsTakenForIsShownFirst) {
    const std::string gate = "class Gate:\n    def shut(self):\n        return 1\n";
    const std::string yard =
        "class Yard:\n    class Gate:\n        def shut(self):\n            return 2\n";
    unseen("pkg/gates.py", gate);
    unseen("pkg/yards.py", yard);
    events_->add(repo(), "", ulsp::watch::WatchEvent::Kind::overflow);
    ASSERT_FALSE(call("settle").is_error);
    const std::string twice = R"("handle":"Gate.shut","new_name":"bolt")";
    EXPECT_TRUE(answer("rename", twice, true).starts_with("status: applied\n"));
    EXPECT_EQ(slurp(repo() / "pkg/gates.py"),
              "class Gate:\n    def bolt(self):\n        return 1\n");
    events_->add(repo(), "", ulsp::watch::WatchEvent::Kind::overflow);
    ASSERT_FALSE(call("settle").is_error);
    const auto again = answer("rename", twice, true);
    EXPECT_TRUE(again.starts_with("status: refused\n")) << again;
    EXPECT_NE(again.find("(pkg/yards.py:3): \"Gate.shut\" is taken for Yard.Gate.shut, and so "
                         "shown first: 1 edit in 1 file; nothing was written\n"),
              std::string::npos)
        << again;
    EXPECT_NE(again.find("+        def bolt(self):\n"), std::string::npos) << again;
    EXPECT_EQ(slurp(repo() / "pkg/yards.py"), yard);
    EXPECT_TRUE(answer("rename", twice, true).starts_with("status: applied\n")) << "it was shown";
}

TEST_F(EngineMcpUnseenWrite, SoIsItWithAnEditAndAPreviewIsWhatShowsIt) {
    unseen("pkg/yards.py",
           "class Yard:\n    class Gate:\n        def shut(self):\n            return 2\n");
    events_->add(repo(), "", ulsp::watch::WatchEvent::Kind::overflow);
    ASSERT_FALSE(call("settle").is_error);
    const auto body = [](const std::string& text) {
        return R"("handle":"Gate.shut","op":"replace_body","text":"def shut(self):\n    return )" +
               text + "\"";
    };
    const auto first = answer("edit_symbol", body("3"), true);
    EXPECT_TRUE(first.starts_with("status: refused\n")) << first;
    EXPECT_NE(first.find("\"Gate.shut\" is taken for Yard.Gate.shut"), std::string::npos) << first;
    EXPECT_TRUE(answer("edit_symbol", body("3"), true).starts_with("status: applied\n"));
    events_->add(repo(), "", ulsp::watch::WatchEvent::Kind::overflow);
    ASSERT_FALSE(call("settle").is_error);
    EXPECT_TRUE(answer("edit_symbol", body("4"), false).starts_with("status: preview\n"));
    EXPECT_TRUE(answer("edit_symbol", body("4"), true).starts_with("status: applied\n"));
}

// The edits are the same, and the file that was to go along stays.
class EngineMcpUnseenFile : public EngineMcpUnseenWrite {
protected:
    void SetUp() override {
        spit(repo() / "rs/Cargo.toml", "[package]\nname = \"a\"\nversion = \"0.1.0\"\n");
        spit(repo() / "rs/src/lib.rs", "mod till;\n\npub fn run() {\n    till::open();\n}\n");
        spit(repo() / "rs/src/till.rs",
             "pub fn open() {}\n\npub fn again() {\n    crate::till::open();\n}\n");
        start();
    }
};

TEST_F(EngineMcpUnseenFile, AFileThatGoesAlongIsOfThePlan) {
    const std::string module = R"("handle":"rs/src/lib.rs:till","new_name":"desk")";
    const auto preview = answer("rename", module, false);
    EXPECT_NE(preview.find("; its file goes along: rs/src/desk.rs"), std::string::npos) << preview;
    unseen("rs/src/till/more.rs", "pub fn more() {}\n");
    const auto refused = answer("rename", module, true);
    EXPECT_TRUE(refused.starts_with("status: refused\n")) << refused;
    EXPECT_NE(refused.find("more than one file has to be renamed with it"), std::string::npos)
        << refused;
    EXPECT_TRUE(std::filesystem::exists(repo() / "rs/src/till.rs")) << refused;
    EXPECT_EQ(slurp(repo() / "rs/src/lib.rs").find("mod till;"), 0U) << refused;
}

class EngineMcpResumedWrite : public EngineMcpUnseenWrite {
protected:
    EngineMcpResumedWrite() { resumed_ = true; }
};

// The daemon that a preview came from is gone, and what it showed with it.
TEST_F(EngineMcpResumedWrite, IsShownFirst) {
    const auto before = slurp(repo() / "pkg/store.py");
    const auto shown = answer("rename", kRename, true);
    EXPECT_TRUE(shown.starts_with("status: refused\n")) << shown;
    EXPECT_NE(shown.find("another daemon began this session"), std::string::npos) << shown;
    EXPECT_NE(shown.find("+def make_store():\n"), std::string::npos) << shown;
    EXPECT_NE(shown.find(R"("apply":true})"), std::string::npos) << shown;
    EXPECT_EQ(slurp(repo() / "pkg/store.py"), before);
    const auto applied = answer("rename", kRename, true);
    EXPECT_TRUE(applied.starts_with("status: applied\n")) << applied;
}

} // namespace
