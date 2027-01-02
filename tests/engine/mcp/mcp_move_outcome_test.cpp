// What an answer says of a move that somebody else got in the way of, or that did not get to its
// end: outcomes that no call makes by itself (tests/engine/edit/ has those that make them).
#include "../core/spit.hpp"
#include "../core/temp_dir.hpp"
#include "mcp/tools/move_outcome.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::edit::FileMove;
using ulsp::edit::MoveOutcome;
using ulsp::render::Frame;

class EngineMcpMoveOutcome : public ::testing::Test {
protected:
    /// The answer to a move of both files that is made, and came to `done`.
    Frame said(const MoveOutcome& done) const {
        Frame f;
        f.status = "applied";
        f.summary = "src → lib: 2 files moved";
        ulsp::mcp::detail::say_of_move(f, root_, done, moves_);
        return f;
    }

    const ulsp::test::TempDir dir_;
    const fs::path root_ = dir_.path() / "repo";
    const std::vector<FileMove> moves_{{root_ / "src/a.ts", root_ / "lib/a.ts", "a", {}},
                                       {root_ / "src/b.ts", root_ / "lib/b.ts", "b", "import"}};
};

TEST_F(EngineMcpMoveOutcome, AFileAtTwoPlacesIsNoSuccess) {
    MoveOutcome done;
    done.moved = true;
    done.gone = {{0, {}, false}, {1, root_ / "desk/b.ts", false}};
    const auto f = said(done);
    EXPECT_EQ(f.status, "error");
    EXPECT_EQ(f.summary,
              "src → lib: 2 files moved; somebody else moved or removed 2 old files meanwhile");
    EXPECT_TRUE(
        f.body.starts_with("cause: another process moved or removed src/b.ts while this call did\n"
                           "fix: "))
        << f.body;
    EXPECT_NE(f.body.find("\nmoved or removed by somebody else meanwhile (2):\n"
                          "- src/a.ts  it is at lib/a.ts; whether elsewhere too is not known\n"
                          "- src/b.ts  it is at desk/b.ts now, and at lib/b.ts\n"),
              std::string::npos)
        << f.body;
}

TEST_F(EngineMcpMoveOutcome, NorIsOneThatIsNotWhereItWasToGo) {
    MoveOutcome done;
    done.moved = true;
    done.gone = {{1, {}, true}};
    const auto f = said(done);
    EXPECT_EQ(f.status, "error");
    EXPECT_NE(f.body.find("- src/b.ts  not at lib/b.ts\n"), std::string::npos) << f.body;
    EXPECT_NE(f.body.find("\nfix: find it, and put it back at lib/b.ts; what imports it is written "
                          "for lib/b.ts\n"),
              std::string::npos)
        << "there is no other place to remove it from: " << f.body;
}

// The imports are written for the new one, which somebody removed since: the old one is the only
// one, and nobody is told to remove it.
TEST_F(EngineMcpMoveOutcome, NorIsAnOldFileWhoseNewOneIsGone) {
    MoveOutcome done;
    done.moved = true;
    done.left = {{root_ / "src/b.ts", "lib/b.ts is not another file with the text"}};
    const auto f = said(done);
    EXPECT_EQ(f.status, "error");
    EXPECT_TRUE(f.body.starts_with(
        "cause: lib/b.ts is gone since this call put it there, and src/b.ts is the only one there "
        "is of it: lib/b.ts is not another file with the text\nfix: keep src/b.ts, "))
        << f.body;
    EXPECT_EQ(f.body.find("remove the old one"), std::string::npos) << f.body;
}

#if !defined(_WIN32)
// A link that leads to nothing, to itself or to the old one is no second copy.
TEST_F(EngineMcpMoveOutcome, NorIsAnOldFileWhoseNewOneIsALinkToNothing) {
    fs::create_directories(root_ / "lib");
    ulsp::test::spit(root_ / "src/b.ts", "b");
    for (const std::string to : {"none.ts", "b.ts", "../src/b.ts"}) {
        fs::remove(root_ / "lib/b.ts");
        fs::create_symlink(to, root_ / "lib/b.ts");
        MoveOutcome done;
        done.moved = true;
        done.left = {{root_ / "src/b.ts", "lib/b.ts is not another file with the text"}};
        const auto f = said(done);
        EXPECT_EQ(f.status, "error");
        EXPECT_TRUE(f.body.starts_with("cause: lib/b.ts is gone since this call put it there"))
            << f.body;
        EXPECT_NE(f.body.find("\nfix: keep src/b.ts, "), std::string::npos) << f.body;
        EXPECT_EQ(f.body.find("remove the old one"), std::string::npos) << f.body;
    }
}
#endif

// Somebody saved the old one meanwhile: it says something that the new one does not.
TEST_F(EngineMcpMoveOutcome, NorIsAnOldFileThatStaysBesideItsNewOne) {
    MoveOutcome done;
    done.moved = true;
    done.left = {{root_ / "src/b.ts", "it was saved since"}};
    ulsp::test::spit(root_ / "src/b.ts", "a later save");
    ulsp::test::spit(root_ / "lib/b.ts", "b");
    const auto f = said(done);
    EXPECT_EQ(f.status, "error");
    EXPECT_EQ(f.summary, "src → lib: 2 files moved; 1 path could not go");
    EXPECT_TRUE(f.body.starts_with(
        "cause: src/b.ts is still there, beside its new file: it was saved since\nfix: "))
        << f.body;
    EXPECT_NE(f.body.find("still there (1):\n- src/b.ts  it was saved since\n"), std::string::npos)
        << f.body;
}

// Both names can keep working while cleanup remains incomplete.
TEST_F(EngineMcpMoveOutcome, ADirectoryOrANameThatStaysMakesCleanupIncomplete) {
    const ulsp::test::TempDir dir;
    ulsp::test::spit(dir.path() / "src/a.ts", "a");
    fs::create_directories(dir.path() / "lib");
    fs::create_hard_link(dir.path() / "src/a.ts", dir.path() / "lib/a.ts");
    const std::vector<FileMove> moves{{dir.path() / "src/a.ts", dir.path() / "lib/a.ts", "a", {}}};
    MoveOutcome done;
    done.moved = true;
    done.left = {{dir.path() / "src/a.ts", "it cannot be moved"},
                 {dir.path() / "src", "it holds a.ts"}};
    Frame f;
    f.status = "applied";
    ulsp::mcp::detail::say_of_move(f, dir.path(), done, moves);
    EXPECT_EQ(f.status, "error") << f.body;
    EXPECT_NE(f.summary.find("2 paths could not go"), std::string::npos) << f.summary;
    EXPECT_NE(f.body.find("src/a.ts"), std::string::npos) << f.body;
    EXPECT_NE(f.body.find("lib/a.ts"), std::string::npos) << f.body;
    EXPECT_NE(f.body.find("retry"), std::string::npos) << f.body;
}

// Another process made the same move, as far as anybody can see.
TEST_F(EngineMcpMoveOutcome, AnOldFileThatSomebodyElseRemovedIsSaid) {
    MoveOutcome done;
    done.moved = true;
    done.gone = {{0, {}, false}};
    const auto f = said(done);
    EXPECT_EQ(f.status, "applied");
    EXPECT_NE(f.summary.find("; somebody else moved or removed 1 old file meanwhile"),
              std::string::npos)
        << f.summary;
    EXPECT_EQ(f.body.find("cause: "), std::string::npos) << f.body;
}

/// The answer to a move of both files that was blocked by the first.
Frame blocked(const fs::path& root, const std::vector<FileMove>& moves, MoveOutcome done,
              bool drifted) {
    done.blocked = {{0, "the disk is gone", "none", drifted}};
    return ulsp::mcp::detail::unfinished_move(root, "src → lib", done, moves, {});
}

TEST_F(EngineMcpMoveOutcome, NothingWasWrittenIsSaidOnlyWhereThatIsSo) {
    for (const bool drifted : {false, true}) {
        const auto none = blocked(root_, moves_, {}, drifted);
        EXPECT_EQ(none.status, drifted ? "refused" : "error");
        EXPECT_EQ(none.summary, "src → lib: nothing was written: the disk is gone");
        MoveOutcome done;
        done.left = {{root_ / "lib/a.ts", "Input/output error"}};
        const auto some = blocked(root_, moves_, done, drifted);
        EXPECT_EQ(some.status, "error");
        EXPECT_EQ(some.summary, "src → lib: not made, and not all of it is undone: the disk is "
                                "gone; 1 path could not go");
        EXPECT_NE(some.body.find("still there (1):\n- lib/a.ts  Input/output error\n"),
                  std::string::npos)
            << some.body;
    }
}

} // namespace
