// A file is written where the disk cannot swap two names, as NFS: in steps, of which none loses
// what somebody saves there, and the call after one that was killed between two gives the file
// back. The kernel is told to refuse the swap, and the process stands still, or is killed, before
// each of its changes of the disk.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/move_files.hpp"
#include "linux_process.hpp"
#include "stopped_calls.hpp"

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::edit::put_back_stopped;
using ulsp::edit::Replacement;
using ulsp::test::slurp;
using ulsp::test::stagings_below;
using ulsp::test::TempDir;

const std::string kOld = "old\n";
const std::string kNew = "new\n";
const std::string kSaved = "saved\n";

class EngineWrittenInSteps : public ::testing::Test {
protected:
    void SetUp() override { begin(); }

    void begin() {
        dir_.emplace();
        dir_->write("app/main.ts", kOld);
        dir_->write("app/other.ts", kOld);
    }

    fs::path main() const { return dir_->path() / "app/main.ts"; }

    fs::path other() const { return dir_->path() / "app/other.ts"; }

    /// Those that still have the old text, to be given the new one.
    std::vector<Replacement> files() const {
        std::vector<Replacement> out;
        for (const auto& path : {main(), other()}) {
            if (slurp(path) == kOld) {
                out.push_back({path, kOld, kNew});
            }
        }
        return out;
    }

    /// Leaves main.ts as a call does that is killed while nothing has the name. Returns where it
    /// is.
    fs::path take_out(long process = ulsp::test::nobody,
                      const std::string& space = ulsp::test::own_space()) const {
        auto dir = main().parent_path() /
                   ulsp::test::staging_name('w', kOld, kNew, "main.ts", process, space);
        fs::create_directory(dir);
        fs::rename(main(), dir / "main.ts");
        std::ofstream(dir / ulsp::edit::detail::staged_name, std::ios::binary) << kNew;
        return dir;
    }

    void expect_nothing_left() const {
        EXPECT_TRUE(ulsp::edit::clear_stopped(dir_->path(), stagings_below(dir_->path())).empty());
        EXPECT_TRUE(stagings_below(dir_->path()).empty());
    }

    std::optional<TempDir> dir_;
};

// Whether another container is at work nobody here can see, and where somebody has saved by now
// nothing is missing: the directory stays, and is told.
TEST_F(EngineWrittenInSteps, WhatIsNotSurelyLeftBehindStaysWhereItIs) {
    const auto elsewhere = take_out(1, "0badcafe-");
    auto stopped = put_back_stopped(dir_->path());
    EXPECT_TRUE(stopped.back.empty());
    EXPECT_EQ(stopped.stuck, std::vector<fs::path>{elsewhere});
    EXPECT_EQ(ulsp::edit::out_of_its_place(elsewhere), main());
    EXPECT_EQ(slurp(elsewhere / "main.ts"), kOld);

    begin();
    const auto aside = take_out();
    dir_->write("app/main.ts", kSaved);
    stopped = put_back_stopped(dir_->path());
    EXPECT_TRUE(stopped.back.empty());
    EXPECT_TRUE(stopped.stuck.empty());
    EXPECT_EQ(slurp(main()), kSaved);
    const std::vector<fs::path> all{aside};
    EXPECT_EQ(ulsp::edit::clear_stopped(dir_->path(), all), all);
    EXPECT_EQ(slurp(aside / "main.ts"), kOld);

#if !defined(_WIN32)
    begin();
    const auto at_work = take_out(::getppid());
    stopped = put_back_stopped(dir_->path());
    EXPECT_TRUE(stopped.back.empty());
    EXPECT_TRUE(stopped.stuck.empty());
    EXPECT_TRUE(fs::exists(at_work / "main.ts"));
#endif
}

#if defined(__linux__)
using ulsp::edit::replace_files;
using ulsp::test::Ended;
using ulsp::test::refuse;
using ulsp::test::save_by_rename;
using ulsp::test::stop_before_change;
using ulsp::test::Went;

bool no_swap() {
    return refuse(SYS_renameat2, EINVAL);
}

// The kill came right behind the swap, and who had the old file open has it still.
TEST_F(EngineWrittenInSteps, AnOldFileThatAProgramIsWritingToStaysWhereACallLeftIt) {
    const auto aside = main().parent_path() / ulsp::test::staging_name('w', kOld, kNew, "main.ts");
    fs::create_directory(aside);
    fs::rename(main(), aside / "main.ts");
    dir_->write("app/main.ts", kNew);
    std::ofstream program(aside / "main.ts", std::ios::app | std::ios::binary);
    if (!ulsp::edit::detail::is_open_for_writing(aside / "main.ts")) {
        GTEST_SKIP() << "this disk does not tell who has a file open";
    }
    const std::vector<fs::path> all{aside};
    EXPECT_EQ(ulsp::edit::left_by_stopped(dir_->path(), all), all);
    EXPECT_EQ(ulsp::edit::clear_stopped(dir_->path(), all), all);
    program << kSaved << std::flush;
    EXPECT_EQ(slurp(aside / "main.ts"), kOld + kSaved);
    program.close();
    fs::resize_file(aside / "main.ts", kOld.size());
    EXPECT_TRUE(ulsp::edit::clear_stopped(dir_->path(), all).empty());
}

class EngineEachStep : public EngineWrittenInSteps {
protected:
    /// Runs `body` anew for each of its changes of the disk, with `then` right before that one, and
    /// `check` after it, and once more with neither a stop nor `then`. False: this system lets no
    /// process be watched.
    template <class Body, class Then, class Check>
    bool at_each(const Body& body, const Then& then, const Check& check) {
        constexpr int far_more_than_it_makes = 500;
        int nth = 1;
        for (bool stopped = true; stopped && !HasFailure(); ++nth) {
            SCOPED_TRACE("before change " + std::to_string(nth));
            begin();
            stopped = false;
            const auto ended = stop_before_change(nth, body, [&] {
                stopped = true;
                return then();
            });
            if (ended == Ended::not_traced) {
                return false;
            }
            EXPECT_NE(ended, Ended::failed) << "it came to something else, or crashed";
            check(stopped);
            EXPECT_LT(nth, far_more_than_it_makes);
        }
        EXPECT_GT(nth, 10) << "it has more to do than that";
        return true;
    }

    /// Writes both files, or finds that other.ts cannot be written and takes main.ts back.
    Went write(bool gives_up) const {
        if (!no_swap()) {
            return Went::nowhere;
        }
        const auto out = replace_files(files(), [&](const fs::path& path) {
            if (gives_up && path == other()) {
                throw ulsp::core::IoError("test", "the disk is full", "make room");
            }
        });
        return gives_up && out.written == 2 ? Went::wrong : Went::well;
    }
};

#define SKIP_IF_NOT_WATCHED(answer)                                                                \
    if (!(answer)) {                                                                               \
        GTEST_SKIP() << "this system lets no process be watched, or refuses no call for one";      \
    }

// By a rename, as most editors do: the one save that a rename of ours would take away.
TEST_F(EngineEachStep, WhatIsSavedRightBeforeItStays) {
    for (const bool gives_up : {false, true}) {
        SCOPED_TRACE(gives_up ? "taken back" : "written");
        SKIP_IF_NOT_WATCHED(
            at_each([&] { return write(gives_up); },
                    [&] {
                        save_by_rename(main(), kSaved);
                        return true;
                    },
                    [&](bool saved) {
                        EXPECT_EQ(slurp(main()), saved ? kSaved : gives_up ? kOld : kNew);
                        EXPECT_TRUE(stagings_below(dir_->path()).empty());
                    }));
    }
}

// The file that is out is a save already, and then there is a second one in its place.
TEST_F(EngineEachStep, ASaveThatCannotGoBackForALaterOneIsKeptAndNamed) {
    const std::string later = "later\n";
    int kept = 0;
    SKIP_IF_NOT_WATCHED(at_each(
        [&] {
            if (!no_swap()) {
                return Went::nowhere;
            }
            const std::vector<Replacement> one{{main(), kOld, kNew}};
            const auto out =
                replace_files(one, [](const fs::path& path) { save_by_rename(path, kSaved); });
            return out.written == 0 && out.blocked.size() == 1 &&
                           (out.blocked[0].drifted ||
                            slurp(ulsp::test::kept_copy(out.blocked[0].problem)) == kSaved)
                       ? Went::well
                       : Went::wrong;
        },
        [&] {
            if (!fs::exists(main())) {
                save_by_rename(main(), later);
            }
            return true;
        },
        [&](bool /*stopped*/) {
            const auto stagings = stagings_below(dir_->path());
            if (slurp(main()) != later) {
                EXPECT_EQ(slurp(main()), kSaved);
                EXPECT_TRUE(stagings.empty());
                return;
            }
            ++kept;
            ASSERT_EQ(stagings.size(), 1U) << "and the new text, which nobody needs, is not in it";
            EXPECT_EQ(slurp(stagings[0] / "main.ts"), kSaved);
            EXPECT_EQ(ulsp::edit::left_by_stopped(dir_->path(), stagings), stagings);
        }));
    EXPECT_GT(kept, 0);
}

TEST_F(EngineEachStep, KilledRightBeforeItTheNextCallGivesTheFileBack) {
    for (const bool gives_up : {false, true}) {
        SCOPED_TRACE(gives_up ? "taken back" : "written");
        int missing = 0;
        SKIP_IF_NOT_WATCHED(at_each([&] { return write(gives_up); }, [] { return false; },
                                    [&](bool /*killed*/) {
                                        std::vector<fs::path> gone;
                                        for (const auto& path : {main(), other()}) {
                                            if (!fs::exists(path)) {
                                                gone.push_back(path);
                                            }
                                        }
                                        missing += static_cast<int>(gone.size());
                                        const auto stopped = put_back_stopped(dir_->path());
                                        EXPECT_EQ(stopped.back, gone);
                                        EXPECT_TRUE(stopped.stuck.empty());
                                        for (const auto& path : {main(), other()}) {
                                            const auto text = slurp(path);
                                            EXPECT_TRUE(text == kOld || text == kNew)
                                                << path << ": " << text;
                                        }
                                        const auto again = files();
                                        EXPECT_EQ(replace_files(again).written, again.size());
                                        EXPECT_EQ(slurp(main()), kNew);
                                        EXPECT_EQ(slurp(other()), kNew);
                                        expect_nothing_left();
                                    }));
        EXPECT_EQ(missing, 2) << "once for each write, and for what is taken back";
    }
}

TEST_F(EngineEachStep, KilledWhileItIsGivenBackItIsThereAllTheSame) {
    constexpr int more_than_it_makes = 20;
    for (int nth = 1; nth < more_than_it_makes && !HasFailure(); ++nth) {
        SCOPED_TRACE("killed before change " + std::to_string(nth));
        begin();
        take_out();
        const auto ended = ulsp::test::kill_before_change(nth, [&] {
            if (!no_swap()) {
                return Went::nowhere;
            }
            return put_back_stopped(dir_->path()).back.size() == 1 ? Went::well : Went::wrong;
        });
        SKIP_IF_NOT_WATCHED(ended != Ended::not_traced);
        EXPECT_NE(ended, Ended::failed);
        static_cast<void>(put_back_stopped(dir_->path()));
        EXPECT_EQ(slurp(main()), kOld);
        expect_nothing_left();
        if (ended == Ended::by_itself) {
            EXPECT_GT(nth, 3) << "it has more to do than that";
            return;
        }
    }
    ADD_FAILURE() << "it came to no end";
}

// That a file can come back is tried before it is taken out.
TEST_F(EngineEachStep, WithoutRoomForANameNothingIsTakenOut) {
    SKIP_IF_NOT_WATCHED(at_each(
        [&] {
            if (!no_swap() || !refuse(SYS_linkat, ENOSPC)) {
                return Went::nowhere;
            }
            const auto out = replace_files(files());
            return out.written == 0 && !out.failed && out.blocked.size() == 1 &&
                           out.blocked[0].problem.find(std::system_category().message(ENOSPC)) !=
                               std::string::npos
                       ? Went::well
                       : Went::wrong;
        },
        [&] {
            EXPECT_EQ(slurp(main()), kOld);
            return true;
        },
        [&](bool /*stopped*/) {
            EXPECT_EQ(slurp(main()), kOld);
            EXPECT_EQ(slurp(other()), kOld);
            EXPECT_TRUE(stagings_below(dir_->path()).empty());
        }));
}

// The directory takes no more names once the file is out: neither text can get its own again.
TEST_F(EngineEachStep, AFileThatCannotGoBackIsNamedAndTheNextCallGivesItBack) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes to a read-only directory";
    }
    const auto let_in = [&](fs::perms mode) { fs::permissions(main().parent_path(), mode); };
    for (const std::string& after : {kNew, kOld}) { // one that is to hold what it holds too
        int closed = 0;
        SKIP_IF_NOT_WATCHED(at_each(
            [&] {
                if (!no_swap()) {
                    return Went::nowhere;
                }
                const std::vector<Replacement> one{{main(), kOld, after}};
                const auto out = replace_files(one);
                // It is no answer then that nothing was written: nothing has the name.
                const bool told =
                    out.failed ? out.left.size() == 1 &&
                                     slurp(ulsp::test::kept_copy(out.failed->problem)) == kOld
                               : out.blocked.empty();
                return told && out.written == 1 ? Went::well : Went::wrong;
            },
            [&] {
                if (!fs::exists(main())) {
                    let_in(fs::perms::owner_read | fs::perms::owner_exec);
                }
                return true;
            },
            [&](bool /*stopped*/) {
                let_in(fs::perms::owner_all);
                if (fs::exists(main())) {
                    EXPECT_EQ(slurp(main()), after);
                } else {
                    ++closed;
                    EXPECT_EQ(put_back_stopped(dir_->path()).back, std::vector<fs::path>{main()});
                    EXPECT_EQ(slurp(main()), kOld);
                }
                expect_nothing_left();
            }));
        EXPECT_GT(closed, 0);
    }
}

// The second file cannot be written, and somebody has the first one open by then: the new one, that
// has the name. It stays for that, and the old one is told, whether the disk can swap or not.
TEST_F(EngineEachStep, WhoHasTheNewFileOpenForWritingKeepsItToo) {
    std::ofstream program(main(), std::ios::app | std::ios::binary);
    if (!ulsp::edit::detail::is_open_for_writing(main())) {
        GTEST_SKIP() << "this disk does not tell who has a file open";
    }
    program.close();
    constexpr int never = 1000;
    for (const bool swaps : {true, false}) {
        SCOPED_TRACE(swaps ? "by a swap" : "in steps");
        begin();
        const auto ended = ulsp::test::kill_before_change(never, [&] {
            if (!swaps && !no_swap()) {
                return Went::nowhere;
            }
            const auto out = replace_files(files(), [&](const fs::path& path) {
                if (path == other()) {
                    program.open(main(), std::ios::app | std::ios::binary);
                    throw ulsp::core::IoError("test", "the disk is full", "make room");
                }
            });
            program << kSaved << std::flush;
            return out.failed && out.left.size() == 1 && out.left[0].file == 0 &&
                           out.left[0].problem.find("is open in a program") != std::string::npos &&
                           slurp(ulsp::test::kept_copy(out.left[0].problem)) == kOld
                       ? Went::well
                       : Went::wrong;
        });
        SKIP_IF_NOT_WATCHED(ended != Ended::not_traced);
        EXPECT_EQ(ended, Ended::by_itself);
        EXPECT_EQ(slurp(main()), kNew + kSaved);
        EXPECT_EQ(slurp(other()), kOld);
    }
}

TEST_F(EngineEachStep, WhoHasItOpenForWritingKeepsIt) {
    std::ofstream program(main(), std::ios::app | std::ios::binary);
    if (!ulsp::edit::detail::is_open_for_writing(main())) {
        GTEST_SKIP() << "this disk does not tell who has a file open";
    }
    const auto twin = dir_->path() / "twin.ts";
    fs::create_hard_link(main(), twin);
    constexpr int never = 1000;
    const auto ended = ulsp::test::kill_before_change(never, [&] {
        if (!no_swap()) {
            return Went::nowhere;
        }
        const auto out = replace_files(files());
        return out.written == 0 && out.blocked.size() == 1 &&
                       out.blocked[0].problem.find("is open in a program") != std::string::npos
                   ? Went::well
                   : Went::wrong;
    });
    SKIP_IF_NOT_WATCHED(ended != Ended::not_traced);
    EXPECT_EQ(ended, Ended::by_itself);
    program << kSaved << std::flush;
    EXPECT_EQ(slurp(main()), kOld + kSaved);
    EXPECT_TRUE(fs::equivalent(main(), twin));
    EXPECT_TRUE(stagings_below(dir_->path()).empty());
}
#endif

} // namespace
