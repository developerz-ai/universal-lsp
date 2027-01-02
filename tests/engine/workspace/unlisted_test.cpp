// "Could not look" is not "is not there": what is known of a directory stays while it cannot be
// listed, whatever comes to the workspace meanwhile, and is looked at again once it can be. At a
// limit of open files that is every directory, and the files in it can be read again a moment
// later.
#include "../core/temp_dir.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"
#include "git_index_writer.hpp"
#include "git_repository.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;
using Paths = std::vector<std::string>;

/// Its files can be read by their names, and it says none.
constexpr auto unlisted = fs::perms::owner_exec | fs::perms::owner_write;

class EngineUnlisted : public testing::Test {
protected:
    void SetUp() override {
        if (::geteuid() == 0) {
            GTEST_SKIP() << "root reads every directory";
        }
        clock_.advance(std::chrono::hours(24 * 365 * 100)); // no file is of this moment
        fs::create_directories(at("shut/in"));
        dir_.write("a.c", "a");
        dir_.write("shut/b.c", "b");
        dir_.write("shut/in/c.c", "c");
    }

    void TearDown() override {
        std::error_code gone;
        fs::permissions(dir_.path(), fs::perms::owner_all, gone);
        fs::permissions(at("shut"), fs::perms::owner_all, gone);
    }

    fs::path at(const std::string& path) const { return dir_.path() / path; }

    Workspace open() {
        return Workspace(dir_.path(), pool_, clock_, ulsp::test::fake_watcher(kernel_),
                         GitEnv{at("no-home"), {}});
    }

    ulsp::test::TempDir dir_;
    ulsp::core::BackgroundPool pool_{2};
    ulsp::core::FakeClock clock_;
    ulsp::test::FakeKernel kernel_;
};

// After a walk that could not list it nothing has the ignore rules of what is in there, and a file
// without them reads as an ignored one: the next save took it out of the index.
TEST_F(EngineUnlisted, ASaveInItIsNotTheEndOfTheFile) {
    Workspace ws = open();
    for (const std::string where : {"shut", ""}) {
        SCOPED_TRACE(where);
        fs::permissions(at(where), unlisted);
        kernel_.subtree("");
        EXPECT_EQ(ws.settle().changed, Paths{});
        kernel_.path("shut/b.c");
        kernel_.path("shut/in/c.c");
        kernel_.subtree("shut/in/");
        EXPECT_EQ(ws.settle().changed, Paths{});
        EXPECT_EQ(ws.files().live_count(), 3U);
        EXPECT_FALSE(ws.status().problems.empty());

        fs::permissions(at(where), fs::perms::owner_all);
        dir_.write("shut/b.c", "saved, " + where);
        kernel_.path("shut/b.c");
        EXPECT_EQ(ws.settle().changed, Paths{"shut/b.c"});
        EXPECT_TRUE(ws.status().problems.empty());
    }
}

// Two levels below one that may not be entered the system does not say "no such file", and that
// was heard. A file saved a moment ago is always looked at once more.
TEST_F(EngineUnlisted, WhatIsBelowOneThatMayNotBeEnteredIsNotGone) {
    Workspace ws = open();
    fs::permissions(at("shut"), fs::perms::none);
    kernel_.path("shut/b.c");
    kernel_.path("shut/in/c.c");
    EXPECT_EQ(ws.settle().changed, Paths{});
    kernel_.subtree("shut/in/");
    EXPECT_EQ(ws.settle().changed, Paths{});
    EXPECT_EQ(ws.files().live_count(), 3U);

    fs::permissions(at("shut"), fs::perms::owner_all);
    fs::remove_all(at("shut/in"));
    kernel_.path("shut/in/c.c");
    EXPECT_EQ(ws.settle().changed, Paths{"shut/in/c.c"}) << "this one is gone";
}

// What `ulsp.toml` and the names leave out is known without a look at the directory.
TEST_F(EngineUnlisted, WhatUlspTomlExcludesIsGoneAllTheSame) {
    Workspace ws = open();
    fs::permissions(at("shut"), fs::perms::none);
    dir_.write("ulsp.toml", "[index]\nexclude = [\"/shut/b.c\"]\n");
    EXPECT_EQ(ws.settle().changed, (Paths{"shut/b.c", "ulsp.toml"}));
    dir_.write("ulsp.toml", "[index]\nexclude = [\"/shut/b.c\", \"in/\"]\n");
    EXPECT_EQ(ws.settle().changed, (Paths{"shut/in/c.c", "ulsp.toml"}));
    EXPECT_EQ(ws.files().live_count(), 2U);
}

// The same where it is the ignore rules that cannot be read, which hides no directory.
TEST_F(EngineUnlisted, SoIsADirectoryBelowRulesThatCannotBeRead) {
    dir_.write("shut/.gitignore", "\n");
    Workspace ws = open();
    fs::permissions(at("shut/.gitignore"), fs::perms::none);
    dir_.write("ulsp.toml", "[index]\nexclude = [\"in/\"]\n");
    EXPECT_EQ(ws.settle().changed, (Paths{"shut/in/c.c", "ulsp.toml"}));
    kernel_.path("shut/in/c.c");
    EXPECT_EQ(ws.settle().changed, Paths{}) << "nor does a save bring it back";
}

// At a limit of open files git's index cannot be read either, and what it tracks is what says that
// a `vendor/` is the user's own.
TEST_F(EngineUnlisted, ANameTakesNothingAwayWhileNobodyKnowsWhatGitTracks) {
    dir_.write("shut/vendor/d.c", "d");
    ulsp::test::write_git_index(dir_.path(), {"shut/vendor/d.c"});
    const ulsp::test::GitRepository git(at(".git"));
    const Workspace before = open();
    ASSERT_TRUE(before.files().find("shut/vendor/d.c").has_value());
    fs::permissions(at("shut"), fs::perms::none);
    fs::permissions(at(".git/index"), fs::perms::none);
    const Workspace ws(dir_.path(), pool_, clock_, ulsp::test::fake_watcher(kernel_),
                       GitEnv{at("no-home"), {}}, before.files());
    EXPECT_TRUE(ws.files().find("shut/vendor/d.c").has_value());
}

// No event says that a directory can be listed again, so a client that waits for the index asks.
TEST_F(EngineUnlisted, OneOfWhichSomethingIsKnownIsLookedAtAgainWhenAClientSettles) {
    Workspace ws = open();
    fs::permissions(at("shut"), fs::perms::none);
    kernel_.subtree("");
    EXPECT_EQ(ws.settle().changed, Paths{});
    fs::permissions(at("shut"), fs::perms::owner_all);
    dir_.write("shut/b.c", "saved while nobody saw it");
    EXPECT_EQ(ws.look_at_unwatched(), 0U) << "it has a watch";
    EXPECT_EQ(ws.settle().changed, Paths{"shut/b.c"});
    EXPECT_TRUE(ws.status().problems.empty());
}

// Nor is it forgotten where nothing is known of it: what may be in there stops a rename, and would
// for ever.
TEST_F(EngineUnlisted, SoIsOneOfWhichNothingIsKnown) {
    fs::permissions(at("shut"), fs::perms::none);
    Workspace ws = open();
    EXPECT_EQ(ws.files().live_count(), 1U);
    ws.look_at_unwatched();
    EXPECT_EQ(ws.settle().changed, Paths{});
    EXPECT_EQ(ws.status().problems.size(), 1U) << "said once";
    fs::permissions(at("shut"), fs::perms::owner_all);
    ws.look_at_unwatched();
    EXPECT_EQ(ws.settle().changed, (Paths{"shut/b.c", "shut/in/c.c"}));
    EXPECT_TRUE(ws.status().problems.empty());
}

TEST_F(EngineUnlisted, OneThatIsGoneIsNoProblemAnyMore) {
    fs::permissions(at("shut"), fs::perms::none);
    Workspace ws = open();
    EXPECT_EQ(ws.status().problems.size(), 1U);
    fs::permissions(at("shut"), fs::perms::owner_all);
    fs::remove_all(at("shut"));
    kernel_.subtree("shut/");
    EXPECT_EQ(ws.settle().changed, Paths{});
    EXPECT_TRUE(ws.status().problems.empty());
}

// It is listed, and what is in it cannot be looked at: each file was a problem of its own, and
// one that was known was taken for gone.
TEST_F(EngineUnlisted, OneThatMayBeListedAndNotEnteredIsOneProblem) {
    Workspace ws = open();
    dir_.write("shut/d.c", "d");
    fs::permissions(at("shut"), fs::perms::owner_read);
    kernel_.subtree("");
    EXPECT_EQ(ws.settle().changed, Paths{});
    EXPECT_EQ(ws.files().live_count(), 3U);
    ASSERT_EQ(ws.status().problems.size(), 1U) << "nor is what is in it said beside it";
    EXPECT_EQ(ws.status().problems.front().path, "shut/");
}

// What was wrong with a file is said while it is so, and once.
TEST_F(EngineUnlisted, AFileThatCannotBeReadIsAProblemUntilItCan) {
    fs::permissions(at("a.c"), fs::perms::none);
    Workspace ws = open();
    kernel_.path("a.c");
    EXPECT_EQ(ws.settle().changed, Paths{});
    ASSERT_EQ(ws.status().problems.size(), 1U);
    EXPECT_EQ(ws.status().problems.front().path, "a.c");
    fs::permissions(at("a.c"), fs::perms::owner_all);
    ws.look_at_unwatched();
    EXPECT_EQ(ws.settle().changed, Paths{"a.c"});
    EXPECT_TRUE(ws.status().problems.empty());
}

// Its own rules bring back what one above leaves out. A file was gone for want of them, and no
// question for what could not be read had it.
TEST_F(EngineUnlisted, AGitignoreThatCannotBeReadIsOneUntilItCan) {
    dir_.write(".gitignore", "*.gen.c\n");
    dir_.write("shut/.gitignore", "!keep.gen.c\n");
    dir_.write("shut/keep.gen.c", "k");
    fs::permissions(at("shut/.gitignore"), fs::perms::none);
    Workspace ws = open();
    EXPECT_FALSE(ws.files().find("shut/keep.gen.c").has_value());
    const auto unread = ws.unread();
    ASSERT_EQ(unread.size(), 1U);
    EXPECT_EQ(unread.front().path, "shut/.gitignore");
    ws.look_at_unwatched();
    static_cast<void>(ws.settle());
    EXPECT_EQ(ws.unread().size(), 1U) << "it still cannot";
    fs::permissions(at("shut/.gitignore"), fs::perms::owner_all);
    ws.look_at_unwatched();
    static_cast<void>(ws.settle());
    EXPECT_TRUE(ws.files().find("shut/keep.gen.c").has_value());
    EXPECT_TRUE(ws.unread().empty());
}

// What they had brought back was gone as soon as they could not be read any more.
TEST_F(EngineUnlisted, WhatItBroughtBackStaysTillItSaysOtherwise) {
    const std::string kept = "shut/keep.gen.c";
    dir_.write(".gitignore", "*.gen.c\n");
    dir_.write("shut/.gitignore", "!*.gen.c\n");
    dir_.write(kept, "k");
    dir_.write("shut/gone.gen.c", "g");
    Workspace ws = open();
    EXPECT_TRUE(ws.files().find(kept).has_value());
    fs::permissions(at("shut/.gitignore"), fs::perms::none);
    kernel_.subtree("");
    EXPECT_EQ(ws.settle().changed, Paths{});
    EXPECT_TRUE(ws.files().find(kept).has_value());
    EXPECT_EQ(ws.unread().size(), 1U);

    dir_.write(kept, "saved meanwhile");
    kernel_.path(kept);
    EXPECT_EQ(ws.settle().changed, Paths{kept});
    EXPECT_TRUE(ws.files().find(kept).has_value());
    fs::remove(at("shut/gone.gen.c"));
    kernel_.subtree("shut/");
    EXPECT_EQ(ws.settle().changed, Paths{"shut/gone.gen.c"});

    fs::permissions(at("shut/.gitignore"), fs::perms::owner_all);
    dir_.write("shut/.gitignore", "\n");
    ws.look_at_unwatched();
    EXPECT_EQ(ws.settle().changed, (Paths{"shut/.gitignore", kept}));
    EXPECT_FALSE(ws.files().find(kept).has_value());
}

} // namespace
#endif
