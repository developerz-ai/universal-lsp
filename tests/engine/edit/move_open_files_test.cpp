// edit::move_files and a file that others have: a process that writes to it, another name, a second
// call of the same move. What does not change is not copied, so nothing of it is left behind.
#include "edit_files.hpp"
#include "engine/edit/move_files.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <sys/xattr.h>
#endif
#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::edit::FileMove;
using ulsp::edit::move_files;
using ulsp::edit::Replacement;
using ulsp::test::entries;
using ulsp::test::slurp;
using ulsp::test::TempDir;

class EngineMoveOpenFiles : public ::testing::Test {
protected:
    void SetUp() override {
        dir_.write("dev.log", "one\n");
        dir_.write("main.ts", "import './util'\n");
        dir_.write("util.ts", "import './log'\n");
    }

    fs::path at(const std::string& path) const { return dir_.path() / path; }

    std::vector<FileMove> log() const {
        return {{at("dev.log"), at("lib/dev.log"), "one\n", std::nullopt}};
    }

    /// One whose text changes, and the file that names it.
    std::vector<FileMove> util() const {
        return {{at("util.ts"), at("lib/util.ts"), "import './log'\n", "import '../log'\n"}};
    }

    std::vector<Replacement> main() const {
        return {{at("main.ts"), "import './util'\n", "import './lib/util'\n"}};
    }

    TempDir dir_;
};

// A database in WAL mode, a log: `mv` leaves the process with the file it has.
TEST_F(EngineMoveOpenFiles, WhoHasItOpenGoesOnWritingToIt) {
    std::ofstream process(at("dev.log"), std::ios::app);
    const auto out = move_files(dir_.path(), log(), {});
    EXPECT_TRUE(out.moved);
#if defined(_WIN32)
    process.close(); // Windows lets nobody take the name of a file that is open so
    static_cast<void>(move_files(dir_.path(), log(), {}));
    process.open(at("lib/dev.log"), std::ios::app);
#endif
    process << "two\n" << std::flush;
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\n");
    EXPECT_FALSE(fs::exists(at("dev.log")));
}

TEST_F(EngineMoveOpenFiles, WhatIsWrittenWhileItMovesIsInTheNewOne) {
    std::ofstream process(at("dev.log"), std::ios::app);
    const auto out = move_files(dir_.path(), log(), {}, {}, [&](const fs::path& path) {
        if (path == at("dev.log")) {
            process << "two\n" << std::flush;
        }
    });
#if !defined(_WIN32)
    EXPECT_TRUE(out.left.empty()) << out.left[0].why;
    EXPECT_FALSE(fs::exists(at("dev.log")));
#endif
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\n");
}

TEST_F(EngineMoveOpenFiles, ItsOtherNamesAndItsTimeStay) {
    fs::create_hard_link(at("dev.log"), at("other.log"));
    const auto written = fs::last_write_time(at("dev.log")) - std::chrono::hours(1);
    fs::last_write_time(at("dev.log"), written);
#if defined(__linux__)
    const bool marked = ::setxattr(at("dev.log").c_str(), "user.mark", "x", 1, 0) == 0;
#endif
    EXPECT_TRUE(move_files(dir_.path(), log(), {}).moved);
    EXPECT_FALSE(fs::exists(at("dev.log")));
    EXPECT_TRUE(fs::equivalent(at("lib/dev.log"), at("other.log")));
    EXPECT_EQ(fs::last_write_time(at("lib/dev.log")), written);
#if defined(__linux__)
    if (marked) {
        char value = 0;
        EXPECT_EQ(::getxattr(at("lib/dev.log").c_str(), "user.mark", &value, 1), 1);
    }
#endif
}

// Its old name is another file by now, and the newest one.
TEST_F(EngineMoveOpenFiles, ASaveByRenameMeanwhileStays) {
    const auto out = move_files(dir_.path(), log(), main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts")) {
            ulsp::test::save_by_rename(at("dev.log"), "saved");
        }
    });
    EXPECT_TRUE(out.moved);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].path, at("dev.log"));
    EXPECT_EQ(slurp(at("dev.log")), "saved");
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\n");
}

TEST_F(EngineMoveOpenFiles, WhatComesToTheNewPlaceMeanwhileStays) {
    const auto out = move_files(dir_.path(), log(), main(), {}, [&](const fs::path& path) {
        if (path == at("lib/dev.log")) {
            std::ofstream(path) << "somebody's";
        }
    });
    EXPECT_FALSE(out.moved);
    EXPECT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(slurp(at("lib/dev.log")), "somebody's");
    EXPECT_EQ(slurp(at("dev.log")), "one\n");
    EXPECT_EQ(slurp(at("main.ts")), "import './util'\n");
}

// Both names are of one file after a kill, and either may go but not the last.
TEST_F(EngineMoveOpenFiles, TheSameCallGoesOnFromBothNames) {
    fs::create_directories(at("lib"));
    fs::create_hard_link(at("dev.log"), at("lib/dev.log"));
    const auto out = move_files(dir_.path(), log(), {});
    EXPECT_TRUE(out.moved);
    EXPECT_TRUE(out.left.empty());
    EXPECT_FALSE(fs::exists(at("dev.log")));
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\n");
}

TEST_F(EngineMoveOpenFiles, AStopTakesTheNewNameBackAndNotTheFile) {
    bool saved = false;
    const auto out = move_files(dir_.path(), log(), main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts") && !std::exchange(saved, true)) {
            std::ofstream(path) << "saved"; // so it is not written
        }
    });
    EXPECT_FALSE(out.moved);
    EXPECT_EQ(slurp(at("main.ts")), "saved");
    EXPECT_EQ(slurp(at("dev.log")), "one\n");
    EXPECT_FALSE(fs::exists(at("lib")));
    EXPECT_EQ(entries(dir_), 3); // and nothing staged
}

#if !defined(_WIN32)
// The last of its saves is out of its place when the move gives up, and may be the one copy: it is
// kept, and the answer has its path.
TEST_F(EngineMoveOpenFiles, AStopByAProgramThatNeverStopsSavingNamesTheCopyItKeeps) {
    int saves = 0;
    const auto out = move_files(dir_.path(), log(), main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts") && saves < 100) {
            ulsp::test::save_by_rename(path, std::to_string(++saves));
        }
    });
    EXPECT_FALSE(out.moved);
    EXPECT_FALSE(fs::exists(at("lib")));
    ASSERT_EQ(out.blocked.size(), 1U);
    const auto kept = ulsp::test::staged_beside(at("main.ts"));
    ASSERT_FALSE(kept.empty());
    EXPECT_EQ(slurp(kept / "main.ts"), std::to_string(saves));
    EXPECT_NE(out.blocked[0].problem.find((kept / "main.ts").string()), std::string::npos)
        << out.blocked[0].problem;
}
#endif

// Two servers that share no daemon are asked for the same move. The one that finds its importer
// written gives up and takes its new file back, on which the other one relied.
TEST_F(EngineMoveOpenFiles, ANewFileThatAnotherCallTakesBackIsThereAgain) {
    std::vector<FileMove> both = util();
    both.push_back(log().front());
    const auto out = move_files(dir_.path(), both, main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts")) {
            fs::remove_all(at("lib"));
        }
    });
    EXPECT_TRUE(out.moved);
    EXPECT_TRUE(out.left.empty());
    EXPECT_EQ(slurp(at("main.ts")), "import './lib/util'\n");
    EXPECT_EQ(slurp(at("lib/util.ts")), "import '../log'\n");
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\n");
    EXPECT_FALSE(fs::exists(at("util.ts")));
    EXPECT_FALSE(fs::exists(at("dev.log")));
}

#if !defined(_WIN32)
/// Has a process make the move that is killed before `path` is written, or once it is out of its
/// place.
void killed_at(const fs::path& root, const std::vector<FileMove>& moves,
               const std::vector<Replacement>& edits, const fs::path& path) {
    const auto child = ::fork();
    ASSERT_NE(child, -1);
    if (child == 0) {
        static_cast<void>(move_files(root, moves, edits, {}, [&](const fs::path& at) {
            if (at == path) {
                ::_exit(0); // no destructor runs, as with SIGKILL
            }
        }));
        ::_exit(1);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "it was never there";
}

TEST_F(EngineMoveOpenFiles, KilledBeforeTheImporterIsWritten) {
    std::vector<FileMove> both = util();
    both.push_back(log().front());
    killed_at(dir_.path(), both, main(), at("main.ts"));
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
    EXPECT_EQ(slurp(at("lib/util.ts")), "import '../log'\n");
    EXPECT_TRUE(fs::equivalent(at("dev.log"), at("lib/dev.log")));

    const auto out = move_files(dir_.path(), both, main());
    EXPECT_TRUE(out.moved);
    EXPECT_TRUE(out.left.empty());
    EXPECT_EQ(entries(dir_), 2) << "main.ts, lib: what the dead one had staged is gone";
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\n");
}

TEST_F(EngineMoveOpenFiles, KilledWithTheOldNameOutOfItsPlace) {
    killed_at(dir_.path(), log(), {}, at("dev.log"));
    EXPECT_FALSE(fs::exists(at("dev.log")));
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\n");
    std::ofstream(at("lib/dev.log"), std::ios::app) << "two\n"; // the process goes on

    const auto resumed = ulsp::edit::finish_move(dir_.path(), at("dev.log"), at("lib/dev.log"));
    EXPECT_EQ(resumed.finished, 1U);
    EXPECT_TRUE(resumed.back.empty());
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\n");
    EXPECT_EQ(entries(dir_), 3); // main.ts, util.ts, lib
}
#endif

} // namespace
