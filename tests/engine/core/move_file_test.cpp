#include "engine/core/handles.hpp"
#include "engine/core/move_file.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

class EngineMoveFile : public testing::Test {
protected:
    EngineMoveFile() {
        std::ofstream(from_) << "new";
        std::ofstream(to_) << "old";
    }

    std::string text() const {
        std::stringstream text;
        text << std::ifstream(to_).rdbuf();
        return text.str();
    }

    TempDir dir_;
    fs::path from_ = dir_.path() / "from";
    fs::path to_ = dir_.path() / "to";
    int waits_ = 0;
};

TEST_F(EngineMoveFile, ReplacesWhatIsThereWithoutAWait) {
    EXPECT_FALSE(core::move_file(from_, to_, [&] { ++waits_; }));
    EXPECT_EQ(text(), "new");
    EXPECT_FALSE(fs::exists(from_));
    EXPECT_EQ(waits_, 0);
}

TEST_F(EngineMoveFile, SaysAtOnceWhatNoWaitWouldMend) {
    fs::remove(from_);
    EXPECT_EQ(core::move_file(from_, to_, [&] { ++waits_; }), std::errc::no_such_file_or_directory);
    EXPECT_EQ(text(), "old");
    EXPECT_EQ(waits_, 0);
}

// A test that damages a file was green or red by what it did not get to write.
TEST_F(EngineMoveFile, ATestIsToldWhatItCouldNotWrite) {
    spit(to_, "newer");
    EXPECT_EQ(text(), "newer");
    fs::create_directory(dir_.path() / "taken");
    EXPECT_THROW(spit(dir_.path() / "taken", "a file"), core::IoError);
}

#if defined(_WIN32)
TEST_F(EngineMoveFile, ATestWaitsForWhoHasTheFileOpen) {
    auto open = core::own_handle(::CreateFileW(to_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    ASSERT_NE(open, nullptr);
    EXPECT_TRUE(written(to_, "newer"));
    EXPECT_EQ(text(), "old");
    EXPECT_FALSE(written(to_, "newer", [&] {
        if (++waits_ == 2) {
            open.reset();
        }
    }));
    EXPECT_EQ(waits_, 2);
    EXPECT_EQ(text(), "newer");
}

TEST_F(EngineMoveFile, WaitsForWhoHasEitherOpenAndNotForEver) {
    for (const auto& busy : {to_, from_}) {
        std::ofstream(from_) << "new";
        waits_ = 0;
        auto open =
            core::own_handle(::CreateFileW(busy.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        ASSERT_NE(open, nullptr);
        EXPECT_TRUE(core::move_file(from_, to_, [&] { ++waits_; }));
        EXPECT_EQ(waits_, 10) << "a second, and then the refusal";
        waits_ = 0;
        EXPECT_FALSE(core::move_file(from_, to_, [&] {
            if (++waits_ == 2) {
                open.reset();
            }
        }));
        EXPECT_EQ(waits_, 2);
        EXPECT_EQ(text(), "new");
    }
}
#endif

} // namespace
} // namespace ulsp::test
