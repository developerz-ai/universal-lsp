// edit::move_files moves files and writes who names them: whatever stops it, everything is as it
// was, or both the old file and the new are there and the same call goes on.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/move_files.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::edit::FileMove;
using ulsp::edit::move_files;
using ulsp::edit::Replacement;
using ulsp::test::entries;
using ulsp::test::slurp;
using ulsp::test::TempDir;

class EngineMoveFiles : public ::testing::Test {
protected:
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
    const auto out = move_files(dir_.path(), moves(), edits());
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
    std::ofstream(at("lib/deep/util.ts")) << "somebody's";
    const auto out = move_files(dir_.path(), moves(), edits());
    EXPECT_FALSE(out.moved);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_NE(out.blocked[0].problem.find("is there already"), std::string::npos);
    EXPECT_EQ(slurp(at("lib/deep/util.ts")), "somebody's");
    EXPECT_EQ(slurp(at("a.ts")), "import './util'\n");
    EXPECT_TRUE(fs::exists(at("util.ts")));
}

// Two moves at once: the other one puts its file there behind our look.
TEST_F(EngineMoveFiles, NorWhatComesWhileItIsStaged) {
    const auto out = move_files(dir_.path(), moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("lib/deep/util.ts")) {
            std::ofstream(path) << "somebody's";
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
        std::ofstream(at(changed)) << "saved";
        const auto out = move_files(dir_.path(), moves(), edits());
        EXPECT_FALSE(out.moved) << changed;
        ASSERT_EQ(out.blocked.size(), 1U) << changed;
        EXPECT_TRUE(out.blocked[0].drifted) << changed;
        EXPECT_EQ(slurp(at(changed)), "saved");
        std::ofstream(at(changed)) << was;
        expect_untouched(); // the directories made for it are gone too
    }
}

TEST_F(EngineMoveFiles, StoppedHalfWayBothAreThereAndTheSameCallGoesOn) {
    const auto stopped = move_files(dir_.path(), moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("b.ts")) {
            throw ulsp::core::IoError("test", "the disk is full", "make room");
        }
    });
    EXPECT_TRUE(stopped.moved);
    ASSERT_TRUE(stopped.failed);
    EXPECT_EQ(stopped.written, 1U);
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n"); // b.ts needs it
    EXPECT_EQ(slurp(at("lib/deep/util.ts")), "import '../../log'\n");
    EXPECT_EQ(slurp(at("b.ts")), "import './util'\n");

    auto rest = edits();
    rest.erase(rest.begin()); // what a new plan has: a.ts leads to the new file
    const auto done = move_files(dir_.path(), moves(), rest);
    EXPECT_TRUE(done.moved);
    EXPECT_FALSE(done.failed);
    expect_moved();
}

TEST_F(EngineMoveFiles, ASaveOfTheOldFileMeanwhileStays) {
    const auto out = move_files(dir_.path(), moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("b.ts")) {
            ulsp::test::save_by_rename(at("util.ts"), "saved");
        }
    });
    EXPECT_TRUE(out.moved);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0], at("util.ts"));
    EXPECT_EQ(slurp(at("util.ts")), "saved");
    EXPECT_EQ(slurp(at("lib/deep/util.ts")), "import '../../log'\n");
}

// The one moment at which its old name has no file: a process killed there has moved everything,
// and leaves a copy in a directory of a name that no walk enters (workspace/defaults.cpp).
TEST_F(EngineMoveFiles, AnOldFileGoesByWayOfAStagingDirectory) {
    std::vector<fs::path> aside;
    const auto out = move_files(dir_.path(), moves(), edits(), {}, [&](const fs::path& path) {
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
    const auto out = move_files(dir_.path(), moves(), edits(), {}, [&](const fs::path& path) {
        if (path == at("util.ts")) {
            throw ulsp::core::IoError("test", "the disk is gone", "none");
        }
    });
    EXPECT_TRUE(out.moved);
    EXPECT_EQ(out.left, std::vector<fs::path>{at("util.ts")});
    EXPECT_EQ(slurp(at("util.ts")), "import './log'\n");
    EXPECT_EQ(entries(dir_), 4); // a.ts, b.ts, lib, util.ts
}

TEST_F(EngineMoveFiles, AFileThatStaysAsItIs) {
    dir_.write("art.bin", "x");
    dir_.write("there.bin", "y");
    const std::vector<FileMove> onto{{at("art.bin"), at("there.bin"), "x", std::nullopt}};
    EXPECT_EQ(move_files(dir_.path(), onto, {}).blocked.size(), 1U);
    EXPECT_EQ(slurp(at("there.bin")), "y");
    dir_.write("there.bin", "x"); // what a call that was stopped has put there
    EXPECT_TRUE(move_files(dir_.path(), onto, {}).moved);
    EXPECT_EQ(slurp(at("there.bin")), "x");
    EXPECT_FALSE(fs::exists(at("art.bin")));
}

#if !defined(_WIN32)
// Between the check and the removal the new directory became a link to the old one.
TEST_F(EngineMoveFiles, ALinkThatComesInThePlaceOfTheNewDirectory) {
    const std::vector<FileMove> one{{at("a.ts"), at("lib/a.ts"), "import './util'\n", {}}};
    const auto out = move_files(dir_.path(), one, {}, {}, [&](const fs::path& path) {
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

TEST_F(EngineMoveFiles, ADirectoryGoesWithWhatWasInIt) {
    dir_.write("old/deep/x.ts", "x");
    const std::vector<FileMove> one{{at("old/deep/x.ts"), at("new/deep/x.ts"), "x", "x"}};
    const std::vector<fs::path> emptied{at("old/deep"), at("old")};
    EXPECT_TRUE(move_files(dir_.path(), one, {}, emptied).moved);
    EXPECT_FALSE(fs::exists(at("old")));
    EXPECT_EQ(slurp(at("new/deep/x.ts")), "x");

    // What nobody listed is not ours to remove.
    const std::vector<FileMove> back{{at("new/deep/x.ts"), at("old/deep/x.ts"), "x", "x"}};
    dir_.write("new/made-since", "y");
    EXPECT_TRUE(
        move_files(dir_.path(), back, {}, std::vector<fs::path>{at("new/deep"), at("new")}).moved);
    EXPECT_FALSE(fs::exists(at("new/deep")));
    EXPECT_EQ(slurp(at("new/made-since")), "y");
}

// Elsewhere `Util.ts` is another file than `util.ts`, and this is a move like any other.
TEST_F(EngineMoveFiles, AnotherCaseOfTheName) {
    const std::vector<FileMove> one{
        {at("util.ts"), at("Util.ts"), "import './log'\n", "import './log'\n"}};
    const auto out = move_files(dir_.path(), one, {});
    EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
    std::vector<std::string> names;
    for (const auto& each : fs::directory_iterator(dir_.path())) {
        names.push_back(each.path().filename().string());
    }
    std::ranges::sort(names);
    EXPECT_EQ(names, (std::vector<std::string>{"Util.ts", "a.ts", "b.ts"}));
}

} // namespace
