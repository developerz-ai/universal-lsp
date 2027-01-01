// `ulsp update --rollback` that cannot be done, or was killed: the binary that works stays under
// its name, and no copy of it, 30 MB each, stays beside it.
#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/replace.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::test::spit;

const ulsp::update::Accept any = [](const fs::path&) {
    return ulsp::core::Result<std::monostate>(std::monostate{});
};

class EngineUpdateRollback : public testing::Test {
protected:
    fs::path target() const { return dir_.path() / "ulsp"; }

    static std::string slurp(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    std::string running() const { return slurp(target()); }

    std::string previous() const { return slurp(ulsp::update::previous_path(target())); }

    std::vector<std::string> names() const {
        std::vector<std::string> out;
        for (const auto& entry : fs::directory_iterator(dir_.path())) {
            out.push_back(entry.path().filename().string());
        }
        std::ranges::sort(out);
        return out;
    }

    std::string previous_name() const {
        return ulsp::update::previous_path(target()).filename().string();
    }

    ulsp::test::TempDir dir_;
};

// Windows moves the running binary aside first: it has to come back.
TEST_F(EngineUpdateRollback, OneThatFailsLeavesTheBinaryThatWorksAndNoCopyOfIt) {
    spit(target(), "v1");
    ASSERT_TRUE(ulsp::update::replace_binary(target(), "v2", any));
    const auto result = ulsp::update::rollback_binary(target(), [](const fs::path& previous) {
        fs::remove(previous); // so it cannot be moved
        return any(previous);
    });
    ASSERT_FALSE(result);
    EXPECT_NE(result.error().problem().find("cannot restore the previous binary"),
              std::string::npos)
        << result.error().problem();
    EXPECT_EQ(running(), "v2");
    EXPECT_EQ(names(), std::vector<std::string>{"ulsp"});
}

TEST_F(EngineUpdateRollback, WhatAKilledOneLeftGoesWithTheNextAndWithAnUpdate) {
    spit(target(), "v1");
    spit(dir_.path() / ".ulsp.swap-4711", "v0");
    ASSERT_TRUE(ulsp::update::replace_binary(target(), "v2", any));
    EXPECT_EQ(names(), (std::vector<std::string>{previous_name(), "ulsp"}));
    spit(dir_.path() / ".ulsp.swap-4712", "v0");
    ASSERT_TRUE(ulsp::update::rollback_binary(target(), any));
    EXPECT_EQ(running(), "v1");
    EXPECT_EQ(names(), (std::vector<std::string>{previous_name(), "ulsp"}));
}

// By their prefix alone, somebody's notes beside the binary were deleted, or became the previous
// one.
TEST_F(EngineUpdateRollback, AFileThatIsOnlyCalledLikeOneOfOursStays) {
    spit(target(), "v1");
    const std::vector<std::string> theirs{".ulsp.new-features", ".ulsp.old-", ".ulsp.swap-12a",
                                          ".ulsp.swap-notes"};
    for (const auto& name : theirs) {
        spit(dir_.path() / name, name);
    }
    EXPECT_FALSE(ulsp::update::rollback_binary(target(), any)) << "there is none to go back to";
    ASSERT_TRUE(ulsp::update::replace_binary(target(), "v2", any));
    ASSERT_TRUE(ulsp::update::rollback_binary(target(), any));
    for (const auto& name : theirs) {
        EXPECT_EQ(slurp(dir_.path() / name), name);
    }
}

// Killed, or refused by the system, between its last two moves: the one it took out is the only one
// to go back to. The next update deleted it before it knew whether it had anything to put in place.
TEST_F(EngineUpdateRollback, TheBinaryItTookOutIsThePreviousOneWhereThereIsNoOther) {
    spit(target(), "v1");
    spit(dir_.path() / ".ulsp.swap-4711", "v2");
    const auto refused = ulsp::update::replace_binary(
        target(), "v3", [](const fs::path&) -> ulsp::core::Result<std::monostate> {
            return ulsp::core::fail(ulsp::core::IoError("test", "it does not start", "none"));
        });
    ASSERT_FALSE(refused);
    EXPECT_EQ(running(), "v1");
    EXPECT_EQ(previous(), "v2");
    EXPECT_EQ(names(), (std::vector<std::string>{previous_name(), "ulsp"}));

    fs::rename(dir_.path() / previous_name(), dir_.path() / ".ulsp.swap-4712");
    ASSERT_TRUE(ulsp::update::rollback_binary(target(), any)) << "nor did a rollback find it";
    EXPECT_EQ(running(), "v2");
    EXPECT_EQ(previous(), "v1");
}

// Windows moves the running binary before another can take its name: killed in between, what is
// beside the name is all there is.
TEST_F(EngineUpdateRollback, WithNoBinaryUnderItsNameTheCopiesBesideItStay) {
    spit(ulsp::update::previous_path(target()), "v1");
    spit(dir_.path() / ".ulsp.swap-4711", "v2");
    const auto update = ulsp::update::replace_binary(target(), "v3", any);
    ASSERT_FALSE(update);
    EXPECT_NE(update.error().fix().find(ulsp::update::put_back_by_hand(target())),
              std::string::npos)
        << update.error().fix();
    EXPECT_FALSE(ulsp::update::rollback_binary(target(), any));
    EXPECT_EQ(previous(), "v1");
    EXPECT_EQ(slurp(dir_.path() / ".ulsp.swap-4711"), "v2");
}

// Somebody whose new binary does not start runs the one before it where it lies, and that one is
// told to update.
TEST_F(EngineUpdateRollback, TheCopyToGoBackToIsNotReplacedByItself) {
    const fs::path kept = ulsp::update::previous_path(target());
    spit(target(), "broken");
    spit(kept, "v1");
    EXPECT_FALSE(ulsp::update::replaceable(kept)) << "nor does it do so unasked";
    const auto update = ulsp::update::replace_binary(kept, "v3", any);
    ASSERT_FALSE(update);
    EXPECT_NE(update.error().problem().find("the copy an update keeps"), std::string::npos)
        << update.error().problem();
    EXPECT_FALSE(ulsp::update::rollback_binary(kept, any));
    EXPECT_EQ(slurp(kept), "v1");
    EXPECT_EQ(running(), "broken");
    EXPECT_EQ(names(), (std::vector<std::string>{previous_name(), "ulsp"}));
}

#if !defined(_WIN32)
// On a disk that takes `.ULSP.PREVIOUS` for it, that is the same entry. A link stands for it here:
// another name too, by which the one file is reached.
TEST_F(EngineUpdateRollback, NorByAnotherNameThatLeadsToIt) {
    const fs::path kept = ulsp::update::previous_path(target());
    spit(target(), "v2");
    spit(kept, "v1");
    const fs::path other = dir_.path() / ".ULSP.PREVIOUS";
    std::error_code same; // where the disk takes the two for one
    fs::create_symlink(kept.filename(), other, same);
    EXPECT_FALSE(ulsp::update::replaceable(other));
    EXPECT_FALSE(ulsp::update::replace_binary(other, "v3", any));
    EXPECT_EQ(slurp(kept), "v1");
    EXPECT_EQ(slurp(other), "v1");
}

// Nor where the file has more names than the two: how many says nothing of which one this is.
TEST_F(EngineUpdateRollback, NorByAnotherCaseOfItWhateverNamesItHasBeside) {
    const fs::path kept = ulsp::update::previous_path(target());
    spit(target(), "v2");
    spit(kept, "v1");
    fs::create_hard_link(kept, dir_.path() / "backup");
    const fs::path other = dir_.path() / ".ULSP.PREVIOUS";
    std::error_code same; // where the disk takes the two for one
    fs::create_hard_link(kept, other, same);
    EXPECT_FALSE(ulsp::update::replaceable(other));
    EXPECT_FALSE(ulsp::update::replace_binary(other, "v3", any));
    EXPECT_EQ(slurp(kept), "v1");
    EXPECT_EQ(slurp(other), "v1");
    EXPECT_TRUE(ulsp::update::replaceable(target()));
}

// Killed once the running binary had its second name, and before the new one came: there is nothing
// to go back to, and the next update is made.
TEST_F(EngineUpdateRollback, AnUpdateThatWasKilledBeforeItReplacedAnything) {
    spit(target(), "v1");
    fs::create_hard_link(target(), ulsp::update::previous_path(target()));
    const auto back = ulsp::update::rollback_binary(target(), any);
    ASSERT_FALSE(back);
    EXPECT_NE(back.error().problem().find("itself"), std::string::npos) << back.error().problem();
    EXPECT_TRUE(ulsp::update::replaceable(target()));
    ASSERT_TRUE(ulsp::update::replace_binary(target(), "v2", any));
    EXPECT_EQ(running(), "v2");
    EXPECT_EQ(previous(), "v1");
}
#endif

TEST_F(EngineUpdateRollback, TheCommandToDoItByHandIsOfWordsWhateverThePath) {
    const fs::path target = fs::path("/opt/o'brien") / "ulsp";
    const std::string previous = ulsp::update::previous_path(target).string();
#if defined(_WIN32)
    EXPECT_EQ(ulsp::update::put_back_by_hand(target),
              "Move-Item -Force -LiteralPath " + ulsp::core::powershell_word(previous) + " " +
                  ulsp::core::powershell_word(target.string()));
#else
    EXPECT_EQ(ulsp::update::put_back_by_hand(target),
              R"(mv '/opt/o'\''brien/.ulsp.previous' '/opt/o'\''brien/ulsp')");
#endif
}

} // namespace
