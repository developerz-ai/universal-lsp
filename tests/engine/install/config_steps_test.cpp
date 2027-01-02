// A client's config on a disk that cannot swap two names, as NFS. It is replaced in steps, of which
// none loses what the client saves there, and the command after one that was killed between two of
// them gives the config back. The kernel is told to refuse the swap, and the process stands still,
// or is killed, before each of its changes of the disk.
#include "../core/temp_dir.hpp"
#include "../edit/linux_process.hpp"
#include "install/config_publication.hpp"
#include "install/config_recovery.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using ulsp::install::ConfigPublication;
using ulsp::test::Ended;
using ulsp::test::refuse;
using ulsp::test::Went;

std::string slurp(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::stringstream bytes;
    bytes << input.rdbuf();
    return bytes.str();
}

bool no_swap() {
    return refuse(SYS_renameat2, EINVAL);
}

/// The directory of one config, and one edit of it.
struct Config {
    ulsp::test::TempDir dir;
    fs::path file = dir.write("settings.json", "before");
    fs::path retention = dir.path() / "recoveries";

    Went edit() const {
        if (!no_swap()) {
            return Went::nowhere;
        }
        ConfigPublication publication(file, "installed", retention, "operation");
        if (publication.capture("before")) {
            static_cast<void>(publication.finish()); // what it says of a save is not the point
        }
        return Went::well;
    }

    bool holds_somewhere(const std::string& text) const {
        const fs::recursive_directory_iterator all(dir.path());
        return std::any_of(fs::begin(all), fs::end(all), [&](const fs::directory_entry& entry) {
            return entry.is_regular_file() && slurp(entry) == text;
        });
    }
};

TEST(ConfigInSteps, WhatTheClientSavesMeanwhileStays) {
    int over_the_old = 0;
    int over_none = 0;
    for (int nth = 1;; ++nth) {
        ASSERT_LT(nth, 100);
        SCOPED_TRACE("before change " + std::to_string(nth));
        const Config config;
        bool stopped = false;
        const auto ended = ulsp::test::stop_before_change(
            nth, [&] { return config.edit(); },
            [&] {
                stopped = true;
                const bool there = fs::exists(config.file);
                over_the_old += there && slurp(config.file) == "before" ? 1 : 0;
                over_none += there ? 0 : 1;
                fs::rename(config.dir.write("client.tmp", "saved"), config.file);
                if (!there) {
                    EXPECT_TRUE(config.holds_somewhere("before"));
                }
                return true;
            });
        if (ended == Ended::not_traced && nth == 1) {
            GTEST_SKIP() << "this system lets no process be watched, or refuses no call for one";
        }
        ASSERT_EQ(ended, Ended::by_itself);
        if (!stopped) {
            EXPECT_EQ(slurp(config.file), "installed");
            break; // it makes no more changes
        }
        EXPECT_EQ(slurp(config.file), "saved");
    }
    EXPECT_GE(over_the_old, 1);
    EXPECT_GE(over_none, 1) << "while nothing has the name";
}

// A client that finds no config may write one anew, and then the old one is all there is of it.
TEST(ConfigInSteps, TheOldOneIsKeptWhereTheClientMadeANewOne) {
    int over_none = 0;
    for (int nth = 1;; ++nth) {
        ASSERT_LT(nth, 100);
        SCOPED_TRACE("before change " + std::to_string(nth));
        const Config config;
        bool stopped = false;
        bool none = false;
        const auto ended = ulsp::test::stop_before_change(
            nth, [&] { return config.edit(); },
            [&] {
                stopped = true;
                none = !fs::exists(config.file);
                if (none) {
                    config.dir.write("settings.json", "anew");
                }
                return true;
            });
        if (ended == Ended::not_traced && nth == 1) {
            GTEST_SKIP() << "this system lets no process be watched, or refuses no call for one";
        }
        ASSERT_EQ(ended, Ended::by_itself);
        if (!stopped) {
            break;
        }
        if (none) {
            ++over_none;
            EXPECT_EQ(slurp(config.file), "anew");
            EXPECT_TRUE(config.holds_somewhere("before"));
        }
    }
    EXPECT_GE(over_none, 1);
}

TEST(ConfigInSteps, TheNextCommandGivesBackWhatAKilledOneHadTaken) {
    int gone = 0;
    for (int nth = 1;; ++nth) {
        ASSERT_LT(nth, 100);
        SCOPED_TRACE("killed before change " + std::to_string(nth));
        const Config config;
        const auto ended = ulsp::test::kill_before_change(nth, [&] { return config.edit(); });
        if (ended == Ended::not_traced && nth == 1) {
            GTEST_SKIP() << "this system lets no process be watched, or refuses no call for one";
        }
        if (ended == Ended::by_itself) {
            break;
        }
        ASSERT_EQ(ended, Ended::killed);
        const bool taken = !fs::exists(config.file);
        gone += taken ? 1 : 0;
        const auto back = ulsp::install::recover_leftovers(config.file, config.retention);
        ASSERT_TRUE(back) << back.error().what();
        EXPECT_EQ(back.value().find("recovered ") != std::string::npos, taken) << back.value();
        const auto text = slurp(config.file);
        const auto kept = back.value().find("kept a previous");
        if (text == "before") {
            EXPECT_EQ(kept, std::string::npos) << "it is in its place: " << back.value();
        } else {
            EXPECT_FALSE(taken);
            EXPECT_EQ(text, "installed");
            EXPECT_TRUE(config.holds_somewhere("before"));
            EXPECT_EQ(back.value().find("kept a previous", kept + 1), std::string::npos)
                << "twice: " << back.value();
        }
    }
    EXPECT_GE(gone, 1) << "while nothing has the name";
}

// Renamed over, a save in that moment would be lost without a word.
TEST(ConfigInSteps, ADiskThatCannotKeepASaveIsNotWrittenTo) {
    const Config config;
    const auto ended = ulsp::test::stop_before_change(
        1000,
        [&] {
            if (!no_swap() || !refuse(SYS_linkat, EPERM)
#if defined(SYS_link)
                || !refuse(SYS_link, EPERM)
#endif
            ) {
                return Went::nowhere;
            }
            ConfigPublication publication(config.file, "installed", config.retention, "operation");
            if (!publication.capture("before")) {
                return Went::wrong;
            }
            const auto done = publication.finish();
            const bool refused = !done &&
                                 done.error().problem().find("neither swap") != std::string::npos &&
                                 done.error().fix().find("--dry-run") != std::string::npos;
            return refused ? Went::well : Went::wrong;
        },
        [] { return true; });
    if (ended == Ended::not_traced) {
        GTEST_SKIP() << "this system lets no process be watched, or refuses no call for one";
    }
    EXPECT_EQ(ended, Ended::by_itself);
    EXPECT_EQ(slurp(config.file), "before");
    EXPECT_EQ(std::distance(fs::directory_iterator(config.dir.path()), {}), 1) << "nothing is left";
}

} // namespace
