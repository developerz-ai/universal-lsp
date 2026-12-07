#include "engine/core/error.hpp"
#include "engine/core/log.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using ulsp::core::FakeClock;
using ulsp::core::LogConfig;
using ulsp::core::Logger;
using ulsp::core::LogLevel;
using ulsp::test::TempDir;

std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

TEST(EngineLog, WritesOneJsonObjectPerLineWithInjectedTime) {
    const TempDir dir;
    FakeClock clock;
    clock.advance(std::chrono::milliseconds{1'500});
    const auto file = dir.path() / "daemon.log";
    {
        Logger log(LogConfig{.file = file}, clock);
        log.log(LogLevel::info, "indexed", "req-7");
        log.log(LogLevel::warn, "slow");
    }
    EXPECT_EQ(read(file),
              "{\"ts\":\"1970-01-01T00:00:01.500Z\",\"level\":\"info\",\"req\":\"req-7\","
              "\"msg\":\"indexed\"}\n"
              "{\"ts\":\"1970-01-01T00:00:01.500Z\",\"level\":\"warn\",\"msg\":\"slow\"}\n");
}

TEST(EngineLog, LevelsBelowTheMinimumAreDropped) {
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    {
        Logger log(LogConfig{.file = file, .min_level = LogLevel::warn}, clock);
        EXPECT_FALSE(log.enabled(LogLevel::info));
        log.log(LogLevel::debug, "noise");
        log.log(LogLevel::error, "kept");
    }
    EXPECT_EQ(read(file).find("noise"), std::string::npos);
    EXPECT_NE(read(file).find("kept"), std::string::npos);
}

TEST(EngineLog, MessagesAreJsonEscaped) {
    std::string out;
    ulsp::core::append_json_escaped(out, "a\"b\\c\nd\te\x01");
    EXPECT_EQ(out, "a\\\"b\\\\c\\nd\\te\\u0001");
}

TEST(EngineLog, RotationCapsEveryFileAndTheFileCount) {
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    constexpr std::uint64_t cap = 400;
    {
        Logger log(LogConfig{.file = file, .max_file_bytes = cap, .keep_rotated = 2}, clock);
        for (int i = 0; i < 200; ++i) {
            log.log(LogLevel::info, "line " + std::to_string(i));
        }
    }
    std::size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir.path())) {
        ++files;
        EXPECT_LE(entry.file_size(), cap) << entry.path();
    }
    EXPECT_EQ(files, 3U); // daemon.log, .1, .2 — never .3
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "daemon.log.2"));
    EXPECT_NE(read(file).find("line 199"), std::string::npos); // newest in the live file
    EXPECT_NE(read(dir.path() / "daemon.log.1").find("line"), std::string::npos);
}

TEST(EngineLog, KeepZeroRotatesByTruncation) {
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    {
        Logger log(LogConfig{.file = file, .max_file_bytes = 200, .keep_rotated = 0}, clock);
        for (int i = 0; i < 50; ++i) {
            log.log(LogLevel::info, "x");
        }
    }
    EXPECT_LE(std::filesystem::file_size(file), 200U);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "daemon.log.1"));
}

TEST(EngineLog, ZeroCapIsAConfigError) {
    const TempDir dir;
    const FakeClock clock;
    EXPECT_THROW(Logger(LogConfig{.file = dir.path() / "x.log", .max_file_bytes = 0}, clock),
                 ulsp::core::ConfigError);
}

TEST(EngineLog, UnopenableFileIsAnIoError) {
    const TempDir dir;
    const FakeClock clock;
    EXPECT_THROW(Logger(LogConfig{.file = dir.path() / "missing-dir" / "x.log"}, clock),
                 ulsp::core::IoError);
}

} // namespace
