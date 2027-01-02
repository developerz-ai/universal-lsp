// Staging cleanup needs ownership and disuse proofs, not a prefix or equal bytes (stagings.hpp).
#include "edit_files.hpp"
#include "engine/edit/move_files.hpp"
#include "stopped_calls.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::edit::FileMove;
using ulsp::edit::move_files;
using ulsp::edit::Replacement;
using ulsp::test::aside_name;
using ulsp::test::new_name;
using ulsp::test::slurp;
using ulsp::test::staging_name;
using ulsp::test::TempDir;

long own_number() {
#if defined(_WIN32)
    return ::_getpid();
#else
    return ::getpid();
#endif
}

const std::string kOld = "import './util'\n";
const std::string kNew = "import './lib/util'\n";

class EngineStoppedStagings : public ::testing::Test {
protected:
    void SetUp() override {
        dir_.write("util.ts", "import './log'\n");
        dir_.write("main.ts", kOld);
    }

    fs::path at(const std::string& path) const { return dir_.path() / path; }

    std::vector<FileMove> util() const {
        return {{at("util.ts"), at("lib/util.ts"), "import './log'\n", "import '../log'\n"}};
    }

    std::vector<Replacement> main() const { return {{at("main.ts"), kOld, kNew}}; }

    /// Whether clear_stopped() leaves the directory `name`, and says so.
    bool stays(const std::string& name) const {
        const std::vector<fs::path> all{at(name)};
        const auto told = ulsp::edit::clear_stopped(dir_.path(), all);
        EXPECT_EQ(told.size(), fs::exists(at(name)) ? 1U : 0U);
        return !told.empty();
    }

    TempDir dir_;
};

// The swap was made, and then the process was gone. What is held is the file that was there: the
// last one, once somebody has removed the other.
TEST_F(EngineStoppedStagings, AnOldTextGoesOnlyWhileTheNewOneIsInItsPlace) {
    const auto held = staging_name('w', kOld, kNew, "main.ts");
    const std::vector<std::pair<std::optional<std::string>, bool>> cases{
        {std::nullopt, true}, {"saved since\n", true}, {kNew, false}, {kOld, false}};
    for (const auto& [there, kept] : cases) {
        dir_.write(held + "/main.ts", kOld);
        fs::remove(at("main.ts"));
        if (there) {
            dir_.write("main.ts", *there);
        }
        EXPECT_EQ(stays(held), kept) << there.value_or("nothing");
        EXPECT_EQ(fs::exists(at(held + "/main.ts")), kept) << there.value_or("nothing");
    }
}

#if !defined(_WIN32) // where the swap gives the new file what the old one has by then
// It was killed right behind the swap, and somebody had changed the mode of the old file right
// before that: the new one has the mode it had when that was staged.
TEST_F(EngineStoppedStagings, AnOldFileStaysWhereTheNewOneLetsInOthers) {
    const auto held = staging_name('w', kOld, kNew, "main.ts");
    dir_.write(held + "/main.ts", kOld);
    dir_.write("main.ts", kNew);
    fs::permissions(at("main.ts"), fs::perms{0644});
    fs::permissions(at(held + "/main.ts"), fs::perms{0600});
    const std::vector<fs::path> all{at(held)};
    EXPECT_EQ(ulsp::edit::left_by_stopped(dir_.path(), all), all);
    EXPECT_TRUE(stays(held));
    EXPECT_EQ(slurp(at(held + "/main.ts")), kOld);
    fs::permissions(at("main.ts"), fs::perms{0600}); // somebody has looked
    EXPECT_TRUE(ulsp::edit::left_by_stopped(dir_.path(), all).empty());
    EXPECT_FALSE(stays(held));
}
#endif

TEST_F(EngineStoppedStagings, ADisplacedOriginalWithAnotherNameStays) {
    const auto original = staging_name('w', kOld, kNew, "main.ts") + "/main.ts";
    dir_.write(original, kOld);
    dir_.write("main.ts", kNew);
    fs::create_hard_link(at(original), at("alias.ts"));
    const std::vector<fs::path> all{at(original).parent_path()};
    EXPECT_EQ(ulsp::edit::left_by_stopped(dir_.path(), all), all);
    ASSERT_EQ(ulsp::edit::clear_stopped(dir_.path(), all), all);
    EXPECT_EQ(slurp(at(original)), kOld);
    EXPECT_TRUE(fs::equivalent(at(original), at("alias.ts")));
}

TEST_F(EngineStoppedStagings, WhatNoRecordIsOfStays) {
    const auto name = [](const std::string& before, const std::string& after) {
        return staging_name('w', before, after, "main.ts");
    };
    const std::vector<std::pair<std::string, std::string>> others{
        {".ulsp-tmp-notes/draft", kOld},               // somebody's own
        {".ulsp-tmp-1234567/main.ts", kOld},           // of a version before 1.7
        {name(kOld, "other") + "/main.ts", kNew},      // of another edit, and saved since
        {name(kOld, kNew) + "/notes.txt", kOld},       // put there by somebody
        {name("other", kNew) + "/main.ts", "a save"}}; // neither text
    for (const auto& [path, text] : others) {
        dir_.write(path, text);
        EXPECT_TRUE(stays(path.substr(0, path.find('/')))) << path;
        EXPECT_EQ(slurp(at(path)), text) << path;
    }
    const auto two = name(kOld, "two");
    dir_.write(two + "/main.ts", kOld);
    dir_.write(two + "/notes.txt", kOld);
    EXPECT_TRUE(stays(two));
    EXPECT_EQ(slurp(at(two + "/notes.txt")), kOld);
}

// What an answer names that writes nothing: neither what the next call removes by itself, nor what
// is only a record.
TEST_F(EngineStoppedStagings, WhatMayBeTheOnlyCopyIsKnownWithoutRemovingAnything) {
    const FileMove move = util().front();
    const auto save = staging_name('w', kOld, kNew, "main.ts");
    const auto replaced = staging_name('w', kOld, kNew + "\n", "main.ts");
    const auto placed = "lib/" + new_name(*move.before, *move.after, "util.ts", "../util.ts");
    const auto aside = aside_name("x", "x", "gone.ts", "lib/gone.ts", at("lib/gone.ts"));
    dir_.write(save + "/main.ts", "saved\n");
    dir_.write(replaced + "/main.ts", kOld);
    dir_.write("lib/util.ts", *move.after);
    fs::create_directories(at(placed));
    dir_.write(aside + "/gone.ts", "x");
    dir_.write(".ulsp-tmp-notes/draft", "mine");
    fs::create_directories(at(".ulsp-tmp-empty"));
    const std::vector<fs::path> all{at(save),  at(replaced),          at(placed),
                                    at(aside), at(".ulsp-tmp-notes"), at(".ulsp-tmp-empty")};
    EXPECT_EQ(ulsp::edit::left_by_stopped(dir_.path(), all),
              (std::vector<fs::path>{at(save), at(aside), at(".ulsp-tmp-notes")}));
    for (const auto& each : all) {
        EXPECT_TRUE(fs::exists(each)) << each;
        EXPECT_EQ(ulsp::edit::out_of_its_place(each),
                  each == at(aside) ? std::optional(at("gone.ts")) : std::nullopt);
    }
}

// The text of the move begins with that of the draft.
TEST_F(EngineStoppedStagings, ADirectoryOfSomebodysWithOurPrefix) {
    dir_.write("lib/.ulsp-tmp-notes/draft", "import '");
    dir_.write(".ulsp-tmp-notes/draft", "import './lib");
    dir_.write(".ulsp-tmp-empty/.keep", "");
    const auto out = move_files(dir_.path(), util(), main());
    EXPECT_TRUE(out.moved);
    EXPECT_EQ(slurp(at("lib/.ulsp-tmp-notes/draft")), "import '");
    EXPECT_EQ(slurp(at(".ulsp-tmp-notes/draft")), "import './lib");
    EXPECT_TRUE(fs::exists(at(".ulsp-tmp-empty/.keep")));
}

// The disk was full, or the process gone, while they were written: nobody but that process ever had
// what is called so, whatever it says and whoever else writes now.
TEST_F(EngineStoppedStagings, ATextThatWasNotWholeYetGoes) {
    const FileMove move = util().front();
    const auto first = "lib/" + new_name(*move.before, *move.after, "util.ts", "../util.ts");
    const auto second = staging_name('w', kOld, kNew, "main.ts");
    const auto other = staging_name('w', kOld, "import './desk/util'\n", "main.ts");
    const std::string unfinished = std::string("/") + ulsp::test::unfinished_name;
    dir_.write(first + unfinished, move.after->substr(0, 5));
    dir_.write(second + unfinished, "");
    dir_.write(other + unfinished, "import './"); // of a call that nobody repeats
    EXPECT_TRUE(ulsp::edit::left_by_stopped(dir_.path(), std::vector<fs::path>{at(other)}).empty());
    EXPECT_TRUE(move_files(dir_.path(), util(), main()).moved);
    EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
}

// What has the name of the file came out of its place, or may have: a save that has less in it than
// the text of the plan, or the old text itself, which that begins with. With the new file gone it
// is the only copy, also for a call that writes the same text beside it.
TEST_F(EngineStoppedStagings, WhatOnlyBeginsAsTheNewTextIsNoPartOfIt) {
    const std::string longer = kOld + "import './more'\n";
    const auto old_text = staging_name('w', kOld, longer, "gone.ts");
    const auto save = staging_name('w', kOld, longer, "main.ts");
    dir_.write(old_text + "/gone.ts", kOld);
    dir_.write(save + "/main.ts", "import");
    dir_.write("also.ts", kOld);
    const std::vector<Replacement> same{{at("main.ts"), kOld, longer},
                                        {at("also.ts"), kOld, longer}};
    EXPECT_TRUE(move_files(dir_.path(), util(), same).moved);
    EXPECT_EQ(slurp(at(old_text + "/gone.ts")), kOld);
    EXPECT_EQ(slurp(at(save + "/main.ts")), "import");
    EXPECT_TRUE(stays(old_text));
    EXPECT_TRUE(stays(save));
}

// Its directory says that a call has put the new file there; for another text it says nothing.
TEST_F(EngineStoppedStagings, ANewFileCountsAsDoneByItsRecordAlone) {
    const FileMove move = util().front();
    dir_.write("lib/util.ts", *move.after);
    const auto none = move_files(dir_.path(), util(), main());
    ASSERT_EQ(none.blocked.size(), 1U);
    EXPECT_NE(none.blocked[0].problem.find("lib/util.ts is there already"), std::string::npos);
    EXPECT_EQ(slurp(at("main.ts")), kOld);

    fs::create_directories(at("lib/" + new_name("other", *move.after, "util.ts", "../util.ts")));
    fs::create_directories(
        at("lib/" + new_name(*move.before, *move.after, "other.ts", "../util.ts")));
    EXPECT_FALSE(move_files(dir_.path(), util(), main()).moved);

    const auto record = "lib/" + new_name(*move.before, *move.after, "util.ts", "../util.ts");
    fs::create_directories(at(record));
    EXPECT_TRUE(stays(record)) << "the old file is still there, and only this says that it may go";
    const auto out = move_files(dir_.path(), util(), main());
    EXPECT_TRUE(out.moved);
    EXPECT_TRUE(out.left.empty());
    EXPECT_EQ(out.there, std::vector<std::size_t>{0});
    EXPECT_FALSE(fs::exists(at("util.ts")));
    EXPECT_FALSE(fs::exists(at(record)));
    EXPECT_EQ(slurp(at("lib/util.ts")), *move.after);
}

// Who it was made of had the same text, and is another file: what moves now has names and a mode of
// its own, and a process may have it open.
TEST_F(EngineStoppedStagings, ANewFileThatWasMadeOfAnotherOneIsInTheWay) {
    const FileMove move = util().front();
    dir_.write("also.ts", *move.before);
    dir_.write("lib/util.ts", *move.after);
    const auto record = "lib/" + new_name(*move.before, *move.after, "util.ts", "../util.ts");
    fs::create_directories(at(record));
    const std::vector<FileMove> also{{at("also.ts"), move.to, move.before, move.after}};
    const auto out = move_files(dir_.path(), also, {});
    EXPECT_FALSE(out.moved);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_NE(out.blocked[0].problem.find("lib/util.ts is there already"), std::string::npos);
    EXPECT_EQ(slurp(at("also.ts")), *move.before);
    EXPECT_TRUE(fs::exists(at(record))) << "it is still that of the other one";
    EXPECT_TRUE(move_files(dir_.path(), util(), main()).moved);
    EXPECT_FALSE(fs::exists(at("util.ts")));
}

#if !defined(_WIN32) // where the lists of the two are not compared
// It was killed before it had written anything, and then somebody made the new file by hand. A copy
// of ours would be open to whom the old one is.
TEST_F(EngineStoppedStagings, ANewFileWithAnotherModeIsNotTheOneOfTheRecord) {
    const FileMove move = util().front();
    fs::create_directories(
        at("lib/" + new_name(*move.before, *move.after, "util.ts", "../util.ts")));
    dir_.write("lib/util.ts", *move.after);
    fs::permissions(move.from, fs::perms::owner_all);
    const auto out = move_files(dir_.path(), util(), main());
    EXPECT_FALSE(out.moved);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_NE(out.blocked[0].problem.find("lib/util.ts is there already"), std::string::npos);
    EXPECT_EQ(slurp(move.from), *move.before);
    EXPECT_EQ(slurp(at("main.ts")), kOld);
    fs::permissions(move.to, fs::perms::owner_all);
    EXPECT_TRUE(move_files(dir_.path(), util(), main()).moved);
    EXPECT_FALSE(fs::exists(move.from));
}
#endif

// The number of a process says nothing of its own calls: another one is under way in it.
TEST_F(EngineStoppedStagings, ACallOfTheSameProcessIsAtWork) {
    std::vector<fs::path> before;
    bool begun = false;
    const auto out = move_files(dir_.path(), util(), main(), {}, [&](const fs::path& path) {
        if (path != at("lib/util.ts") || std::exchange(begun, true)) {
            return;
        }
        before = ulsp::test::stagings_below(dir_.path());
        const std::vector<Replacement> late{{at("main.ts"), "what it was once\n", kNew}};
        const auto second = move_files(dir_.path(), util(), late);
        EXPECT_FALSE(second.moved);
        EXPECT_FALSE(second.blocked.empty());
        EXPECT_EQ(ulsp::test::stagings_below(dir_.path()), before);
    });
    // Both the destination and the importer are staged before publication.
    EXPECT_EQ(before.size(), 2U);
    EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
    EXPECT_EQ(slurp(at("main.ts")), kNew);
    EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
}

// In two containers each daemon is the first process, and both may work on one directory. Whether
// the other one runs, nobody here can see: what it has stays, and is told but for what is empty.
TEST_F(EngineStoppedStagings, OneOfAnotherContainer) {
    for (const long process : {1L, ulsp::test::nobody, own_number()}) {
        const std::string elsewhere = "0badcafe-";
        const auto text = staging_name('w', kOld, kNew, "main.ts", process, elsewhere);
        const auto part = staging_name('w', kOld, "x", "main.ts", process, elsewhere);
        const auto none = staging_name('w', kOld, "y", "main.ts", process, elsewhere);
        dir_.write(text + "/main.ts", kNew);
        dir_.write(part + "/" + ulsp::test::unfinished_name, "import");
        fs::create_directories(at(none));
        const std::vector<fs::path> all{at(text), at(part), at(none)};
        const std::vector<fs::path> told{at(text), at(part)};
        EXPECT_EQ(ulsp::edit::left_by_stopped(dir_.path(), all), told) << process;
        EXPECT_EQ(ulsp::edit::clear_stopped(dir_.path(), all), told) << process;
        for (const auto& each : all) {
            EXPECT_TRUE(fs::exists(each)) << each;
            EXPECT_TRUE(ulsp::edit::is_made_elsewhere(each)) << each;
        }
        EXPECT_EQ(slurp(at(text + "/main.ts")), kNew);
    }
    EXPECT_FALSE(ulsp::edit::is_made_elsewhere(at(staging_name('w', kOld, kNew, "main.ts"))));
}

// Nor is an old file taken from it, or put back under its hands.
TEST_F(EngineStoppedStagings, AnOldFileThatACallInAnotherContainerHasOutOfItsPlace) {
    const std::string text = "import './log'\n";
    dir_.write("lib/util.ts", text);
    const auto aside =
        aside_name(text, text, "util.ts", "lib/util.ts", at("lib/util.ts"), "0badcafe-");
    fs::create_directories(at(aside));
    fs::rename(at("util.ts"), at(aside + "/util.ts"));
    const auto resumed = ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("lib/util.ts"));
    EXPECT_EQ(resumed.finished, 0U);
    EXPECT_TRUE(resumed.back.empty());
    EXPECT_EQ(slurp(at(aside + "/util.ts")), text);
    EXPECT_EQ(ulsp::edit::out_of_its_place(at(aside)), at("util.ts")) << "and it can be told";
}

#if defined(__linux__)
TEST_F(EngineStoppedStagings, TheNameSaysOfWhichContainerItIs) {
    if (ulsp::test::own_space().empty()) {
        GTEST_SKIP() << "no /proc says which PID namespace this is";
    }
    std::vector<fs::path> made;
    static_cast<void>(move_files(dir_.path(), util(), main(), {}, [&](const fs::path&) {
        const auto now = ulsp::test::stagings_below(dir_.path());
        made.insert(made.end(), now.begin(), now.end());
    }));
    EXPECT_GE(made.size(), 3U) << "of a new file, of an importer and of an old file";
    for (const auto& each : made) {
        EXPECT_NE(each.filename().string().find("-" + ulsp::test::own_space()), std::string::npos)
            << each;
    }
}
#endif

#if !defined(_WIN32)
// In a container each daemon has the number of the one before: what that left is nobody's.
TEST_F(EngineStoppedStagings, OneThatHadTheNumberOfThisProcess) {
    const auto mine = staging_name('w', kOld, kNew, "main.ts", ::getpid());
    dir_.write(mine + "/main.ts", kOld);
    dir_.write("main.ts", kNew);
    EXPECT_FALSE(stays(mine));
    const auto running = staging_name('w', kOld, kNew, "main.ts", ::getppid());
    dir_.write(running + "/main.ts", kOld);
    const std::vector<fs::path> all{at(running)};
    EXPECT_TRUE(ulsp::edit::clear_stopped(dir_.path(), all).empty()) << "it is at work";
    EXPECT_EQ(slurp(at(running + "/main.ts")), kOld);
}
#endif

#if !defined(_WIN32)
// The machine or the container was started again, and the number is that of a process which has
// nothing to do with it: of a container's first one always.
TEST_F(EngineStoppedStagings, AnotherProcessThatGotTheNumberOfTheOneThatWasKilled) {
    std::array<int, 2> staged{};
    ASSERT_EQ(::pipe(staged.data()), 0);
    const auto child = ::fork();
    ASSERT_NE(child, -1);
    if (child == 0) {
        static_cast<void>(move_files(dir_.path(), util(), main(), {}, [&](const fs::path& path) {
            if (path == at("main.ts") && ::write(staged[1], "x", 1) == 1) {
                ::pause(); // until it is killed
            }
        }));
        ::_exit(1);
    }
    ::close(staged[1]); // so that nobody waits for a child that has ended
    char said = 0;
    ASSERT_EQ(::read(staged[0], &said, 1), 1);
    const auto all = ulsp::test::stagings_below(dir_.path());
    EXPECT_EQ(all.size(), 2U) << "of the new file, and of who imports it";
    EXPECT_TRUE(ulsp::edit::clear_stopped(dir_.path(), all).empty());
    EXPECT_EQ(ulsp::test::stagings_below(dir_.path()), all) << "it is at work";
    ::kill(child, SIGKILL);
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    for (const auto& each : all) {
        auto name = each.filename().string();
        const auto its = "-p" + std::to_string(child);
        ASSERT_NE(name.find(its), std::string::npos) << name;
        name.replace(name.find(its), its.size(), "-p" + std::to_string(::getppid()));
        fs::rename(each, each.parent_path() / name);
    }
    const auto out = move_files(dir_.path(), util(), main());
    EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
    EXPECT_EQ(slurp(at("main.ts")), kNew);
    EXPECT_FALSE(fs::exists(at("util.ts")));
    EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
    ::close(staged[0]);
}
#endif

// It gave up, and was killed as it took the new file back. The move is still to be made.
TEST_F(EngineStoppedStagings, ANewFileThatWasBeingTakenBack) {
    const FileMove move = util().front();
    const auto aside =
        "lib/" + aside_name(*move.after, *move.before, "util.ts", "../util.ts", move.from);
    dir_.write(aside + "/util.ts", *move.after);
    const auto resumed = ulsp::edit::finish_move(dir_.path(), move.from, move.to);
    EXPECT_EQ(resumed.finished, 0U);
    EXPECT_TRUE(resumed.back.empty());
    EXPECT_FALSE(fs::exists(at(aside)));
    EXPECT_EQ(slurp(move.from), *move.before);

    dir_.write(aside + "/util.ts", "somebody wrote to it\n");
    EXPECT_EQ(ulsp::edit::finish_move(dir_.path(), move.from, move.to).back,
              std::vector<fs::path>{move.to});
    EXPECT_EQ(slurp(move.to), "somebody wrote to it\n");
}

// It was killed with the old file out of its place, and then that is asked to go somewhere else,
// where a file of somebody's has the text, or is one more name of it. The old one did not go there.
TEST_F(EngineStoppedStagings, AnOldFileGoesForNoOtherFileThanItsNewOne) {
    const std::string text = "import './log'\n";
    fs::create_directories(at("desk"));
    for (const bool one_file : {false, true}) {
        const auto aside = aside_name(text, text, "util.ts", "lib/util.ts", at("lib/util.ts"));
        fs::create_directories(at(aside));
        fs::rename(at("util.ts"), at(aside + "/util.ts"));
        if (one_file) {
            fs::create_hard_link(at(aside + "/util.ts"), at("desk/util.ts"));
        } else {
            dir_.write("desk/util.ts", text);
        }
        const auto other = ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("desk/util.ts"));
        EXPECT_EQ(other.finished, 0U);
        EXPECT_EQ(other.back, std::vector<fs::path>{at("util.ts")});
        EXPECT_EQ(slurp(at("util.ts")), text);
        EXPECT_EQ(slurp(at("desk/util.ts")), text);
        EXPECT_FALSE(fs::exists(at(aside)));
        fs::remove(at("desk/util.ts"));
    }
}

// It was killed with the old file gone and before the directory of that was. Another move of a
// file beside it takes nothing away that only the first call, made again, can read.
TEST_F(EngineStoppedStagings, AReceiptIsOfTheCallThatItWasMadeFor) {
    const std::string text = "import './log'\n";
    dir_.write("lib/util.ts", text);
    fs::remove(at("util.ts"));
    const auto receipt = aside_name(text, text, "util.ts", "lib/util.ts", at("lib/util.ts"));
    fs::create_directories(at(receipt));
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"main.ts", "lib/main.ts"}, {"util.ts", "desk/util.ts"}}) {
        EXPECT_EQ(ulsp::edit::finish_move(dir_.path(), at(from), at(to)).finished, 0U);
        const std::vector<fs::path> all{at(receipt)};
        EXPECT_TRUE(ulsp::edit::clear_stopped(dir_.path(), all).empty()) << "nothing is in it";
        EXPECT_TRUE(fs::exists(at(receipt))) << from;
    }
    EXPECT_EQ(ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("lib/util.ts")).finished, 1U);
    EXPECT_FALSE(fs::exists(at(receipt)));

    fs::create_directories(at(receipt));
    dir_.write("util.ts", "a new one\n"); // of which it says nothing
    EXPECT_EQ(ulsp::edit::finish_move(dir_.path(), at("util.ts"), at("desk/util.ts")).finished, 0U);
    EXPECT_FALSE(fs::exists(at(receipt)));
}

// One that a process has out of its place right now is not taken from it.
TEST_F(EngineStoppedStagings, AnOldFileThatACallAtWorkHasOutOfItsPlace) {
    bool looked = false;
    const auto out = move_files(dir_.path(), util(), main(), {}, [&](const fs::path& path) {
        if (path == at("util.ts")) {
            looked = true;
            const auto resumed = ulsp::edit::finish_move(dir_.path(), path, at("lib/util.ts"));
            EXPECT_EQ(resumed.finished, 0U);
            EXPECT_TRUE(resumed.back.empty());
        }
    });
    EXPECT_TRUE(looked);
    EXPECT_TRUE(out.left.empty()) << out.left[0].why;
}

} // namespace
