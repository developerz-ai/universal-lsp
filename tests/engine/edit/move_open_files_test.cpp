// edit::move_files with open files, other names and repeated calls: unchanged files are not copied.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "stopped_calls.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <fcntl.h>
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

    /// Nothing is planned on what is in it, as of a file that is not indexed.
    std::vector<FileMove> written_to() const {
        return {{at("dev.log"), at("lib/dev.log"), std::nullopt, std::nullopt}};
    }

#if defined(_WIN32)
    /// A stream of C++ lets nobody take a name of its file away, nor does SQLite or Python. So
    /// `old` stays, as one more name of the file at `now`, and is told.
    void expect_held(const ulsp::edit::MoveOutcome& out, const std::string& old,
                     const std::string& now) const {
        ASSERT_EQ(out.left.size(), 1U);
        EXPECT_EQ(out.left[0].path, at(old));
        EXPECT_NE(out.left[0].why.find("the two names are one file"), std::string::npos)
            << out.left[0].why;
        EXPECT_TRUE(fs::equivalent(at(old), at(now)));
    }
#endif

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
    std::ofstream process(at("dev.log"), std::ios::app | std::ios::binary);
    const auto out = move_files(dir_.path(), written_to(), {});
    EXPECT_TRUE(out.moved);
    process << "two\n" << std::flush;
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\n");
#if defined(_WIN32)
    expect_held(out, "dev.log", "lib/dev.log");
    process.close(); // and the same call ends it
    EXPECT_TRUE(move_files(dir_.path(), written_to(), {}).left.empty());
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\n");
#endif
    EXPECT_FALSE(fs::exists(at("dev.log")));
}

// With both names there, and with the old one out of its place, where Windows lets it be.
TEST_F(EngineMoveOpenFiles, WhatIsWrittenWhileItMovesIsInTheNewOne) {
    std::ofstream process(at("dev.log"), std::ios::app | std::ios::binary);
    const auto out = move_files(dir_.path(), written_to(), main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts") || path == at("dev.log")) {
            process << (path == at("main.ts") ? "two\n" : "three\n") << std::flush;
        }
    });
    EXPECT_TRUE(out.moved);
#if defined(_WIN32)
    expect_held(out, "dev.log", "lib/dev.log");
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\n");
#else
    EXPECT_TRUE(out.left.empty()) << out.left[0].why;
    EXPECT_FALSE(fs::exists(at("dev.log")));
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\nthree\n");
#endif
}

// The new name goes, or is told: it is no copy, and what is written meanwhile is in the old one.
TEST_F(EngineMoveOpenFiles, AStopWhileAProcessHasItOpen) {
    std::ofstream process(at("dev.log"), std::ios::app | std::ios::binary);
    bool saved = false;
    const auto out = move_files(dir_.path(), written_to(), main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts") && !std::exchange(saved, true)) {
            std::ofstream(path, std::ios::binary) << "saved"; // so it is not written
        }
    });
    EXPECT_FALSE(out.moved);
    process << "two\n" << std::flush;
    EXPECT_EQ(slurp(at("dev.log")), "one\ntwo\n");
#if defined(_WIN32)
    if (!out.left.empty()) { // windows-2025 lets go of the name that nobody opened it by
        expect_held(out, "lib/dev.log", "dev.log");
        return;
    }
#endif
    EXPECT_TRUE(out.left.empty());
    EXPECT_FALSE(fs::exists(at("lib")));
}

// What was put at the new place is somebody's by now. It is not removed, and is not kept quiet.
TEST_F(EngineMoveOpenFiles, AStopNamesTheNewFileThatItLeaves) {
    bool saved = false;
    const auto out = move_files(dir_.path(), util(), main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts") && !std::exchange(saved, true)) {
            std::ofstream(at("lib/util.ts"), std::ios::binary) << "somebody's";
            std::ofstream(path, std::ios::binary) << "saved";
        }
    });
    EXPECT_FALSE(out.moved);
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
    EXPECT_EQ(slurp(at("lib/util.ts")), "somebody's");
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].path, at("lib/util.ts"));
    EXPECT_EQ(out.left[0].why, "it was saved since");
}

// The same by a file of his own that says the same: it has a mode and names that this one had not.
// Whether the text of the new file is planned or it is the old one by a second name.
TEST_F(EngineMoveOpenFiles, AStopLeavesAnotherFileWithTheSameTextAtTheNewPlace) {
    for (const auto& moves : {util(), log()}) {
        const auto& now = moves.front().to;
        const auto text = moves.front().text().value_or("");
        dir_.write("main.ts", "import './util'\n");
        bool saved = false;
        const auto out = move_files(dir_.path(), moves, main(), {}, [&](const fs::path& path) {
            if (path == at("main.ts") && !std::exchange(saved, true)) {
                ulsp::test::save_by_rename(now, text);
                fs::create_hard_link(now, at("mine"));
                std::ofstream(path, std::ios::binary) << "saved";
            }
        });
        EXPECT_FALSE(out.moved);
        ASSERT_TRUE(fs::exists(now)) << "it was not ours to remove";
        EXPECT_TRUE(fs::equivalent(now, at("mine")));
        EXPECT_TRUE(fs::exists(moves.front().from));
        ASSERT_EQ(out.left.size(), 1U);
        EXPECT_EQ(out.left[0].path, now);
        EXPECT_EQ(out.left[0].why, "it is another file by now, with the same text");
        fs::remove(at("mine"));
    }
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

// The new file is made anew, and then another one with the same text is in its place, or one of the
// two is closed to others: that one is somebody's, and the old one may not go for it.
TEST_F(EngineMoveOpenFiles, AnOldFileDoesNotGoForAnotherThanItsNewOne) {
    const auto moved = [&](const std::string& why, const std::function<void()>& meanwhile) {
        SCOPED_TRACE(why);
        SetUp();
        fs::permissions(at("util.ts"), fs::perms{0644});
        const auto out = move_files(dir_.path(), util(), main(), {}, [&](const fs::path& path) {
            if (path == at("main.ts")) {
                meanwhile();
            }
        });
        EXPECT_TRUE(out.moved);
        ASSERT_EQ(out.left.size(), 1U);
        EXPECT_EQ(out.left[0].path, at("util.ts"));
        EXPECT_NE(out.left[0].why.find(why), std::string::npos) << out.left[0].why;
        EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
        EXPECT_EQ(slurp(at("lib/util.ts")), "import '../log'\n");
        fs::remove_all(at("lib"));
    };
    moved("lib/util.ts is another file by now",
          [&] { ulsp::test::save_by_rename(at("lib/util.ts"), "import '../log'\n"); });
#if !defined(_WIN32) // where the lists of the two are not compared
    moved("its mode or its access list is not that of lib/util.ts",
          [&] { fs::permissions(at("util.ts"), fs::perms{0600}); });
    moved("its mode or its access list is not that of lib/util.ts",
          [&] { fs::permissions(at("lib/util.ts"), fs::perms{0600}); });
#endif
}

TEST_F(EngineMoveOpenFiles, WhatComesToTheNewPlaceMeanwhileStays) {
    const auto out = move_files(dir_.path(), log(), main(), {}, [&](const fs::path& path) {
        if (path == at("lib/dev.log")) {
            std::ofstream(path, std::ios::binary) << "somebody's";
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
            std::ofstream(path, std::ios::binary) << "saved"; // so it is not written
        }
    });
    EXPECT_FALSE(out.moved);
    EXPECT_TRUE(out.left.empty());
    EXPECT_EQ(slurp(at("main.ts")), "saved");
    EXPECT_EQ(slurp(at("dev.log")), "one\n");
    EXPECT_FALSE(fs::exists(at("lib")));
    EXPECT_EQ(entries(dir_), 3); // and nothing staged
}

#if !defined(_WIN32)
// The last of its saves is out of its place when the move gives up, and may be the one copy: it is
// kept, and the answer has its path. What is in place was saved over the new text, so both files
// that it may import are there.
TEST_F(EngineMoveOpenFiles, AStopByAProgramThatNeverStopsSavingNamesTheCopyItKeeps) {
    dir_.write("other.ts", "import './util'\n");
    auto users = main();
    users.push_back({at("other.ts"), "import './util'\n", "import './lib/util'\n"});
    int saves = 0;
    bool undo = false;
    const auto out = move_files(dir_.path(), util(), users, {}, [&](const fs::path& path) {
        if (path == at("other.ts")) {
            undo = true;
            throw ulsp::core::IoError("test", "the disk is gone", "none");
        }
        if (undo && path == at("main.ts")) {
            ulsp::test::save_by_rename(path, std::to_string(++saves));
        }
    });
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
    EXPECT_EQ(slurp(at("lib/util.ts")), "import '../log'\n");
    ASSERT_TRUE(out.failed);
    const auto kept = ulsp::test::staged_beside(at("main.ts"));
    ASSERT_FALSE(kept.empty());
    EXPECT_EQ(slurp(kept / "main.ts"), std::to_string(saves));
    ASSERT_EQ(out.stuck.size(), 1U);
    EXPECT_NE(out.stuck[0].problem.find(ulsp::core::path_to_utf8(kept / "main.ts")),
              std::string::npos)
        << out.stuck[0].problem;
}

// A save races with rollback, then a later save uses the new import. Both saves and both import
// targets survive the interrupted rollback.
TEST_F(EngineMoveOpenFiles, ASaveMadeFromTheNewTextKeepsWhatItImports) {
    const std::string with_more = "import './lib/util'\n// mine\n";
    dir_.write("other.ts", "import './util'\n");
    auto users = main();
    users.push_back({at("other.ts"), "import './util'\n", "import './lib/util'\n"});
    int calls = 0;
    const auto out = move_files(dir_.path(), util(), users, {}, [&](const fs::path& path) {
        if (path == at("other.ts")) {
            throw ulsp::core::IoError("test", "the disk is gone", "none");
        }
        if (path != at("main.ts")) {
            return;
        }
        if (++calls == 2) {
            ulsp::test::save_by_rename(path, "import './util'\n// first\n");
        } else if (calls == 3) {
            ulsp::test::save_by_rename(path, with_more);
            throw ulsp::core::IoError("test", "rollback was interrupted", "none");
        }
    });
    EXPECT_EQ(slurp(at("main.ts")), with_more);
    EXPECT_EQ(slurp(at("lib/util.ts")), "import '../log'\n");
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
    EXPECT_TRUE(out.failed);
    ASSERT_EQ(out.stuck.size(), 1U);
    EXPECT_EQ(slurp(ulsp::test::kept_copy(out.stuck[0].problem)), "import './util'\n// first\n");
}
#endif
#if defined(__linux__)
/// Whether the system says of `file` that nobody has it open for writing.
bool tells_of_writers(const fs::path& file) {
    const ulsp::core::UniqueFd open(::open(file.c_str(), O_RDONLY | O_CLOEXEC));
    return ::fcntl(open.get(), F_SETLEASE, F_RDLCK) == 0 &&
           ::fcntl(open.get(), F_SETLEASE, F_UNLCK) == 0;
}

// A save in place is a file that is open till its last byte is written. The new file is another
// one, so the old one stays for it: also where it was written out of its place, before it went.
TEST_F(EngineMoveOpenFiles, AnOldFileThatAProgramIsWritingToStays) {
    if (!tells_of_writers(at("util.ts"))) {
        GTEST_SKIP() << "this disk does not tell who has a file open";
    }
    std::ofstream program(at("util.ts"), std::ios::app | std::ios::binary);
    const auto out = move_files(dir_.path(), util(), main());
    program << "// saved\n" << std::flush;
    EXPECT_TRUE(out.moved);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].path, at("util.ts"));
    EXPECT_EQ(out.left[0].why, "a program has it open and may still write to it");
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n// saved\n");
}

// Nor is a file written over that one has open.
TEST_F(EngineMoveOpenFiles, AnImporterThatAProgramIsWritingToIsNotWritten) {
    if (!tells_of_writers(at("main.ts"))) {
        GTEST_SKIP() << "this disk does not tell who has a file open";
    }
    std::ofstream program(at("main.ts"), std::ios::app | std::ios::binary);
    const auto out = move_files(dir_.path(), util(), main());
    program << "// saved\n" << std::flush;
    EXPECT_FALSE(out.moved);
    EXPECT_TRUE(out.left.empty());
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_NE(out.blocked[0].problem.find("is open in a program"), std::string::npos)
        << out.blocked[0].problem;
    EXPECT_EQ(slurp(at("main.ts")), "import './util'\n// saved\n");
    EXPECT_FALSE(fs::exists(at("lib")));
}
#endif

// Two servers that share no daemon are asked for the same move. The one that finds its importer
// written gives up and takes its new files back, on which the other one relied.
TEST_F(EngineMoveOpenFiles, ANewFileThatAnotherCallTakesBackIsThereAgain) {
    std::vector<FileMove> both = util();
    both.push_back(log().front());
    const auto out = move_files(dir_.path(), both, main(), {}, [&](const fs::path& path) {
        if (path == at("main.ts")) {
            fs::remove(at("lib/util.ts"));
            fs::remove(at("lib/dev.log"));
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
    EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\n");
}

// Then the same file is asked to go elsewhere, where somebody has one with the text of the new one.
TEST_F(EngineMoveOpenFiles, KilledWithTheOldNameOutOfItsPlaceAndThenMovedElsewhere) {
    killed_at(dir_.path(), util(), main(), at("util.ts"));
    EXPECT_FALSE(fs::exists(at("util.ts")));
    dir_.write("desk/util.ts", "import '../log'\n");
    const auto resumed = ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("desk/util.ts"));
    EXPECT_EQ(resumed.finished, 0U);
    EXPECT_EQ(resumed.back, std::vector<fs::path>{at("util.ts")});
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
}

// The same, and since then there is another file at the new place that says what that one said, or
// one of the two lets in others: the old one, with all it has of its own, is put back.
TEST_F(EngineMoveOpenFiles, KilledWithTheOldNameOutOfItsPlaceAndThenAnotherNewFile) {
    const auto killed = [&] {
        fs::remove_all(at("lib"));
        SetUp();
        fs::permissions(at("util.ts"), fs::perms{0644});
        killed_at(dir_.path(), util(), main(), at("util.ts"));
        EXPECT_FALSE(fs::exists(at("util.ts")));
    };
    const auto resumed = [&] {
        return ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("lib/util.ts"));
    };
    const std::vector<fs::path> old{at("util.ts")};
    killed();
    EXPECT_EQ(resumed().finished, 1U);
    EXPECT_FALSE(fs::exists(at("util.ts")));

    killed();
    ulsp::test::save_by_rename(at("lib/util.ts"), "import '../log'\n");
    EXPECT_EQ(resumed().back, old);
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");

    killed();
    fs::permissions(at("lib/util.ts"), fs::perms{0600});
    EXPECT_EQ(resumed().back, old);
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
}

TEST_F(EngineMoveOpenFiles, KilledWithTheOldNameOutOfItsPlace) {
    killed_at(dir_.path(), log(), {}, at("dev.log"));
    EXPECT_FALSE(fs::exists(at("dev.log")));
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\n");
    std::ofstream(at("lib/dev.log"), std::ios::app | std::ios::binary)
        << "two\n"; // the process goes on

    const auto resumed = ulsp::edit::finish_move(dir_.path(), at("dev.log"), at("lib/dev.log"));
    EXPECT_EQ(resumed.finished, 1U);
    EXPECT_TRUE(resumed.back.empty());
    EXPECT_EQ(slurp(at("lib/dev.log")), "one\ntwo\n");
    EXPECT_EQ(entries(dir_), 3); // main.ts, util.ts, lib
}
#endif

} // namespace
