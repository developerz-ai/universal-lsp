// What an answer says of a move that somebody else got in the way of, or that did not get to its
// end: outcomes that no call makes by itself (tests/engine/edit/ has those that make them).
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

    const fs::path root_ = fs::temp_directory_path() / "repo";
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
