// edit::move_files moves files and writes who names them: whatever stops it, everything is as it
// was, or, where that cannot be, both the old file and the new are there and the same call goes on.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/move_files.hpp"
#include "stopped_calls.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::edit::DirectoryMove;
using ulsp::edit::FileMove;
using ulsp::edit::move_files;
using ulsp::edit::MoveOutcome;
using ulsp::edit::Replacement;
using ulsp::test::entries;
using ulsp::test::slurp;
using ulsp::test::TempDir;

/// How many files have each text. What a link leads to is counted where it is.
using Census = std::map<std::string, std::ptrdiff_t>;

class EngineMoveFiles : public ::testing::Test {
protected:
    Census census() const {
        Census out;
        for (const auto& each : fs::recursive_directory_iterator(dir_.path())) {
            if (fs::is_regular_file(each.symlink_status())) {
                ++out[slurp(each.path())];
            }
        }
        return out;
    }

    /// edit::move_files, after which the disk has each text as often as the outcome says: no test
    /// of a move can lose a file unseen. What `fault` does to the disk is its own.
    MoveOutcome moved(const std::vector<FileMove>& moves, const std::vector<Replacement>& edits,
                      const std::vector<DirectoryMove>& directories = {},
                      const ulsp::edit::ReplaceFault& fault = {}) {
        auto due = census();
        const auto add = [](Census& to, const Census& what, std::ptrdiff_t sign) {
            for (const auto& [text, count] : what) {
                to[text] += sign * count;
            }
        };
        std::vector<bool> twice;       // the new file is there from an earlier call
        std::vector<std::string> held; // what the old one has, also where the plan does not say
        for (const auto& move : moves) {
            std::error_code ec;
            held.push_back(move.before ? *move.before : slurp(move.from));
            twice.push_back(fs::exists(move.to) && !fs::equivalent(move.from, move.to, ec));
        }
        ulsp::edit::ReplaceFault counted;
        if (fault) {
            counted = [&](const fs::path& path) {
                add(due, census(), -1);
                try {
                    fault(path);
                } catch (...) {
                    add(due, census(), 1);
                    throw;
                }
                add(due, census(), 1);
            };
        }
        auto out = move_files(dir_.path(), moves, edits, directories, counted);
        if (out.moved) {
            const bool done = !out.failed;
            for (std::size_t i = 0; i < moves.size(); ++i) {
                const bool stays = std::ranges::any_of(out.left, [&](const auto& left) {
                    return left.path.filename() == moves[i].from.filename();
                });
                due[moves[i].text().value_or(held[i])] += twice[i] ? 0 : 1;
                due[held[i]] -= done && !stays ? 1 : 0;
            }
            for (std::size_t i = 0; i < std::min(out.written, edits.size()); ++i) {
                --due[edits[i].before];
                ++due[edits[i].after];
            }
            for (const auto& each : out.stuck) { // the old one is kept beside it
                ++due[edits[each.file - moves.size()].before];
            }
        }
        auto is = census();
        std::erase_if(due, [](const auto& each) { return each.second == 0; });
        EXPECT_EQ(is, due) << "a text is gone, or there once too often";
        return out;
    }

    void SetUp() override {
        dir_.write("util.ts", "import './log'\n");
        dir_.write("a.ts", "import './util'\n");
        dir_.write("b.ts", "import './util'\n");
    }

    fs::path at(const std::string& path) const { return dir_.path() / path; }

    std::vector<FileMove> moves() const {
        return {
            {at("util.ts"), at("lib/deep/util.ts"), "import './log'\n", "import '../../log'\n"}};
    }

    std::vector<Replacement> edits() const {
        return {{at("a.ts"), "import './util'\n", "import './lib/deep/util'\n"},
                {at("b.ts"), "import './util'\n", "import './lib/deep/util'\n"}};
    }

    void expect_untouched() const {
        EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
        EXPECT_EQ(slurp(at("a.ts")), "import './util'\n");
        EXPECT_EQ(slurp(at("b.ts")), "import './util'\n");
        EXPECT_EQ(entries(dir_), 3);
    }

    void expect_moved() const {
        EXPECT_FALSE(fs::exists(at("util.ts")));
        EXPECT_EQ(slurp(at("lib/deep/util.ts")), "import '../../log'\n");
        EXPECT_EQ(slurp(at("a.ts")), "import './lib/deep/util'\n");
        EXPECT_EQ(slurp(at("b.ts")), "import './lib/deep/util'\n");
        EXPECT_EQ(entries(dir_), 3); // a.ts, b.ts, lib: nothing staged is left
    }

    TempDir dir_;
};

TEST_F(EngineMoveFiles, MovesAndWritesThemAll) {
#if !defined(_WIN32)
    ASSERT_EQ(::chmod(at("util.ts").c_str(), 0750), 0);
#endif
    const auto out = moved(moves(), edits());
    EXPECT_TRUE(out.moved);
    EXPECT_TRUE(out.blocked.empty());
    EXPECT_FALSE(out.failed);
    EXPECT_EQ(out.written, 2U);
    EXPECT_TRUE(out.left.empty());
    expect_moved();
#if !defined(_WIN32)
    EXPECT_EQ(fs::status(at("lib/deep/util.ts")).permissions(), static_cast<fs::perms>(0750));
#endif
}

TEST_F(EngineMoveFiles, WhatIsThereIsNotOverwritten) {
    fs::create_directories(at("lib/deep"));
    std::ofstream(at("lib/deep/util.ts"), std::ios::binary) << "somebody's";
    const auto out = moved(moves(), edits());
    EXPECT_FALSE(out.moved);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_NE(out.blocked[0].problem.find("is there already"), std::string::npos);
    EXPECT_EQ(slurp(at("lib/deep/util.ts")), "somebody's");
    EXPECT_EQ(slurp(at("a.ts")), "import './util'\n");
    EXPECT_TRUE(fs::exists(at("util.ts")));
}

// Two moves at once: the other one puts its file there behind our look.
TEST_F(EngineMoveFiles, NorWhatComesWhileItIsStaged) {
    const auto out = moved(moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("lib/deep/util.ts")) {
            std::ofstream(path, std::ios::binary) << "somebody's";
        }
    });
    EXPECT_FALSE(out.moved);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(slurp(at("lib/deep/util.ts")), "somebody's");
    EXPECT_EQ(slurp(at("a.ts")), "import './util'\n");
    EXPECT_TRUE(fs::exists(at("util.ts")));
}

TEST_F(EngineMoveFiles, AFileThatChangedStopsItBeforeAnythingIsDone) {
    for (const std::string changed : {"util.ts", "b.ts"}) {
        const auto was = slurp(at(changed));
        std::ofstream(at(changed), std::ios::binary) << "saved";
        const auto out = moved(moves(), edits());
        EXPECT_FALSE(out.moved) << changed;
        ASSERT_EQ(out.blocked.size(), 1U) << changed;
        EXPECT_TRUE(out.blocked[0].drifted) << changed;
        EXPECT_EQ(slurp(at(changed)), "saved");
        std::ofstream(at(changed), std::ios::binary) << was;
        expect_untouched(); // the directories made for it are gone too
    }
}

TEST_F(EngineMoveFiles, StoppedHalfWayEverythingIsAsItWas) {
    const auto stopped = moved(moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("b.ts")) {
            throw ulsp::core::IoError("test", "the disk is full", "make room");
        }
    });
    EXPECT_FALSE(stopped.moved);
    EXPECT_FALSE(stopped.failed);
    ASSERT_EQ(stopped.blocked.size(), 1U);
    EXPECT_EQ(stopped.blocked[0].file, 2U); // one move, and the second of the edits
    expect_untouched();
}

// Nor can a.ts be put back: it names the new file, which has to stay for it.
TEST_F(EngineMoveFiles, WhereThatCannotBeBothAreThereAndTheSameCallGoesOn) {
    bool full = false;
    const auto stopped = moved(moves(), edits(), {}, [&](const fs::path& path) {
        full = full || path == at("b.ts");
        if (full) {
            throw ulsp::core::IoError("test", "the disk is full", "make room");
        }
    });
    EXPECT_TRUE(stopped.moved);
    ASSERT_TRUE(stopped.failed);
    EXPECT_EQ(stopped.written, 1U);
    ASSERT_EQ(stopped.stuck.size(), 1U);
    EXPECT_EQ(stopped.stuck[0].file, 1U);                // after the one move
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n"); // b.ts needs it
    EXPECT_EQ(slurp(at("lib/deep/util.ts")), "import '../../log'\n");
    EXPECT_EQ(slurp(at("b.ts")), "import './util'\n");

    const auto kept = ulsp::test::kept_copy(stopped.stuck[0].problem);
    EXPECT_EQ(slurp(kept), "import './util'\n") << stopped.stuck[0].problem;

    auto rest = edits();
    // What a new plan has: a.ts leads to the new file.
    rest.erase(rest.begin());
    const auto done = move_files(dir_.path(), moves(), rest); // which lets the kept one go
    EXPECT_TRUE(done.moved);
    EXPECT_FALSE(done.failed);
    expect_moved();
}

TEST_F(EngineMoveFiles, ASaveOfTheOldFileMeanwhileStays) {
    const auto out = moved(moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("b.ts")) {
            ulsp::test::save_by_rename(at("util.ts"), "saved");
        }
    });
    EXPECT_TRUE(out.moved);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].path, at("util.ts"));
    EXPECT_EQ(out.left[0].why, "it was saved since");
    EXPECT_EQ(slurp(at("util.ts")), "saved");
    EXPECT_EQ(slurp(at("lib/deep/util.ts")), "import '../../log'\n");
}

// The one moment at which its old name has no file: a process killed there has moved everything,
// and leaves a copy in a directory of a name that no walk enters (workspace/defaults.cpp).
TEST_F(EngineMoveFiles, AnOldFileGoesByWayOfAStagingDirectory) {
    std::vector<fs::path> aside;
    const auto out = moved(moves(), edits(), {}, [&](const fs::path& path) {
        if (path != at("util.ts")) {
            return;
        }
        EXPECT_FALSE(fs::exists(path));
        EXPECT_EQ(slurp(at("lib/deep/util.ts")), "import '../../log'\n");
        EXPECT_EQ(slurp(at("b.ts")), "import './lib/deep/util'\n");
        for (const auto& each : fs::directory_iterator(dir_.path())) {
            if (each.path().filename().string().starts_with(".ulsp-tmp-")) {
                EXPECT_TRUE(each.is_directory()) << each.path();
                EXPECT_EQ(slurp(each.path() / "util.ts"), "import './log'\n");
                aside.push_back(each.path());
            }
        }
    });
    EXPECT_EQ(aside.size(), 1U);
    EXPECT_TRUE(out.left.empty());
    expect_moved();
}

TEST_F(EngineMoveFiles, AnOldFileThatCannotBeReadAgainGoesBack) {
    const auto out = moved(moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("util.ts")) {
            throw ulsp::core::IoError("test", "the disk is gone", "none");
        }
    });
    EXPECT_TRUE(out.moved);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].path, at("util.ts"));
    EXPECT_EQ(out.left[0].why, "the disk is gone");
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
    EXPECT_EQ(entries(dir_), 4); // a.ts, b.ts, lib, util.ts
}

// The other one has a mode, an owner and names of its own: that it says the same proves nothing.
TEST_F(EngineMoveFiles, AFileThatIsThereIsInTheWayWhateverItSays) {
    dir_.write("art.bin", "x");
    dir_.write("there.bin", "y");
    fs::create_hard_link(at("art.bin"), at("other.bin"));
    const std::vector<FileMove> onto{{at("art.bin"), at("there.bin"), "x", std::nullopt}};
    for (const std::string there : {"y", "x"}) {
        dir_.write("there.bin", there);
        const auto out = moved(onto, {});
        ASSERT_EQ(out.blocked.size(), 1U) << there;
        EXPECT_FALSE(out.moved);
        EXPECT_NE(out.blocked[0].problem.find("is there already"), std::string::npos)
            << out.blocked[0].problem;
        EXPECT_EQ(slurp(at("there.bin")), there);
        EXPECT_TRUE(fs::equivalent(at("art.bin"), at("other.bin")));
    }
    fs::remove(at("there.bin"));
    EXPECT_TRUE(moved(onto, {}).moved);
    EXPECT_TRUE(fs::equivalent(at("there.bin"), at("other.bin")));
    EXPECT_FALSE(fs::exists(at("art.bin")));
}

#if !defined(_WIN32)
// Between the check and the removal the new directory became a link to the old one.
TEST_F(EngineMoveFiles, ALinkThatComesInThePlaceOfTheNewDirectory) {
    const std::vector<FileMove> one{{at("a.ts"), at("lib/a.ts"), "import './util'\n", {}}};
    const auto out = moved(one, {}, {}, [&](const fs::path& path) {
        if (path == at("a.ts")) { // the old file is out of its place
            fs::remove_all(at("lib"));
            fs::create_directory_symlink(".", at("lib"));
        }
    });
    EXPECT_TRUE(out.moved);
    EXPECT_EQ(out.left.size(), 1U);
    EXPECT_EQ(slurp(at("a.ts")), "import './util'\n");
}
#endif

// To move a file is no write to it, as `mv` has it. To write another text into the new one is.
TEST_F(EngineMoveFiles, AReadOnlyFileMovesWithTheTextItHas) {
#if !defined(_WIN32)
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes any file";
    }
#endif
    fs::permissions(at("util.ts"), fs::perms{0444});
    const auto changed = moved(moves(), edits());
    EXPECT_FALSE(changed.moved);
    ASSERT_EQ(changed.blocked.size(), 1U);
    EXPECT_NE(changed.blocked[0].problem.find("util.ts"), std::string::npos);
    expect_untouched();
    const std::vector<FileMove> as_it_is{
        {at("util.ts"), at("lib/util.ts"), "import './log'\n", std::nullopt}};
    EXPECT_TRUE(moved(as_it_is, {}).moved);
    EXPECT_EQ(slurp(at("lib/util.ts")), "import './log'\n");
    EXPECT_FALSE(fs::exists(at("util.ts")));
    // The two names are of one file, so nothing may make it writable to remove the old one.
    const auto now = fs::status(at("lib/util.ts")).permissions();
    fs::permissions(at("lib/util.ts"), fs::perms::owner_all); // so that the test can go
#if defined(_WIN32)
    EXPECT_EQ(now & fs::perms::owner_write, fs::perms::none);
#else
    EXPECT_EQ(now, fs::perms{0444});
#endif
}

TEST_F(EngineMoveFiles, ADirectoryGoesWithWhatWasInIt) {
    dir_.write("old/deep/x.ts", "x");
    fs::create_directories(at("old/empty"));
    const std::vector<FileMove> one{{at("old/deep/x.ts"), at("new/deep/x.ts"), "x", "x"}};
    const std::vector<DirectoryMove> all{{at("old/deep"), at("new/deep")},
                                         {at("old/empty"), at("new/empty")},
                                         {at("old"), at("new")}};
    EXPECT_TRUE(moved(one, {}, all).moved);
    EXPECT_FALSE(fs::exists(at("old")));
    EXPECT_EQ(slurp(at("new/deep/x.ts")), "x");
    EXPECT_TRUE(fs::is_directory(at("new/empty")));

    // What nobody listed is not ours to remove, and is said.
    const std::vector<FileMove> back{{at("new/deep/x.ts"), at("old/deep/x.ts"), "x", "x"}};
    dir_.write("new/made-since", "y");
    const auto out = moved(back, {}, {{at("new/deep"), at("old/deep")}, {at("new"), at("old")}});
    EXPECT_FALSE(fs::exists(at("new/deep")));
    EXPECT_EQ(slurp(at("new/made-since")), "y");
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].path, at("new"));
}

// A kill with the old file out of place leaves both its receipt and the publication receipt.
TEST_F(EngineMoveFiles, ACallKilledWithAnOldFileOutOfItsPlace) {
    const auto killed = [&](const std::string& new_text) {
        fs::path aside;
        const auto kept = at("kept");
        // The directory as it is at that moment, for a process that is killed does nothing more.
        static_cast<void>(moved(moves(), edits(), {}, [&](const fs::path& path) {
            if (path == at("util.ts")) {
                for (const auto& each : fs::directory_iterator(dir_.path())) {
                    if (ulsp::edit::is_staging(each.path().filename())) {
                        aside = each.path();
                        fs::copy(each.path(), kept, fs::copy_options::recursive);
                    }
                }
            }
        }));
        EXPECT_FALSE(aside.empty());
        fs::rename(kept, aside);
        const auto receipt = ulsp::test::new_name("import './log'\n", "import '../../log'\n",
                                                  "util.ts", "../../util.ts");
        fs::create_directories(at("lib/deep") / receipt);
        if (!new_text.empty()) {
            dir_.write("lib/deep/util.ts", new_text);
        }
    };
    killed("");
    auto resumed = ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("lib/deep/util.ts"));
    EXPECT_EQ(resumed.finished, 1U);
    EXPECT_TRUE(resumed.back.empty());
    EXPECT_TRUE(resumed.pending.empty());
    expect_moved(); // and the directory it was in is gone

    fs::remove_all(at("lib"));
    SetUp();
    killed("somebody wrote to the new file since");
    resumed = ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("lib/deep/util.ts"));
    EXPECT_EQ(resumed.finished, 0U);
    EXPECT_EQ(resumed.back, std::vector<fs::path>{at("util.ts")});
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
}

// Elsewhere `Util.ts` is another file than `util.ts`, and this is a move like any other.
TEST_F(EngineMoveFiles, AnotherCaseOfTheName) {
    const std::vector<FileMove> one{
        {at("util.ts"), at("Util.ts"), "import './log'\n", "import './log'\n"}};
    const auto out = moved(one, {});
    EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
    std::vector<std::string> names;
    for (const auto& each : fs::directory_iterator(dir_.path())) {
        names.push_back(each.path().filename().string());
    }
    std::ranges::sort(names);
    EXPECT_EQ(names, (std::vector<std::string>{"Util.ts", "a.ts", "b.ts"}));
}

// No file goes with it by whose path the disk could be told.
TEST_F(EngineMoveFiles, AnotherCaseOfTheNameOfAnEmptyDirectory) {
    fs::create_directories(at("old/deep"));
    const auto out = moved({}, {}, {{at("old/deep"), at("Old/deep")}, {at("old"), at("Old")}});
    EXPECT_TRUE(out.moved);
    EXPECT_TRUE(out.left.empty()) << out.left[0].why;
    std::vector<std::string> names;
    for (const auto& each : fs::directory_iterator(dir_.path())) {
        if (each.is_directory()) {
            names.push_back(each.path().filename().string());
        }
    }
    EXPECT_EQ(names, std::vector<std::string>{"Old"});
    EXPECT_TRUE(fs::is_directory(at("Old/deep")));
}

} // namespace
