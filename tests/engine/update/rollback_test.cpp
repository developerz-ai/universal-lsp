// `ulsp update --rollback` that cannot be done, or was killed: the binary that works stays under
// its name, and no copy of it, 30 MB each, stays beside it.
#include "../core/temp_dir.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/update/replace.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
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

    std::string running() const {
        std::ifstream in(target(), std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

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

TEST_F(EngineUpdateRollback, TheCommandToDoItByHandIsOfWordsWhateverThePath) {
    const fs::path target = fs::path("/home/o'brien") / "ulsp";
    const std::string previous = ulsp::update::previous_path(target).string();
#if defined(_WIN32)
    EXPECT_EQ(ulsp::update::put_back_by_hand(target),
              "Move-Item -Force " + ulsp::core::powershell_word(previous) + " " +
                  ulsp::core::powershell_word(target.string()));
#else
    EXPECT_EQ(ulsp::update::put_back_by_hand(target),
              R"(mv '/home/o'\''brien/.ulsp.previous' '/home/o'\''brien/ulsp')");
#endif
}

} // namespace
