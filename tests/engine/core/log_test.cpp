#include "engine/core/error.hpp"
#include "engine/core/log.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

#if !defined(_WIN32)
#include <unistd.h>
#endif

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
    const unsigned line = __LINE__ + 3;
    {
        Logger log(LogConfig{.file = file}, clock);
        log.log(LogLevel::info, "indexed", "req-7");
        log.log(LogLevel::warn, "slow");
    }
    const auto at = [](unsigned n) {
        // A test file is not one the build ships: its place is "unknown".
        return ",\"at\":\"unknown:" + std::to_string(n) + "\"";
    };
    EXPECT_EQ(read(file), "{\"ts\":\"1970-01-01T00:00:01.500Z\",\"level\":\"info\"" + at(line) +
                              ",\"req\":\"req-7\",\"msg\":\"indexed\"}\n" +
                              "{\"ts\":\"1970-01-01T00:00:01.500Z\",\"level\":\"warn\"" +
                              at(line + 1) + ",\"msg\":\"slow\"}\n");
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

TEST(EngineLog, MalformedUtf8IsReplacedValidMultibyteKept) {
    std::string out;
    // A lone 0xFF, a truncated 3-byte sequence, then valid U+00E9 and U+1F600.
    ulsp::core::append_json_escaped(out, "a\xFF"
                                         "b\xE2\x82"
                                         "c\xC3\xA9\xF0\x9F\x98\x80");
    EXPECT_EQ(out, "a\\ufffdb\\ufffdc\xC3\xA9\xF0\x9F\x98\x80");
}

TEST(EngineLog, EscapingStopsAtTheBudgetOnACharacterBoundary) {
    std::string out;
    EXPECT_FALSE(ulsp::core::append_json_escaped(out, "ab\xC3\xA9", 3)); // U+00E9 is 2 bytes
    EXPECT_EQ(out, "ab");
    out.clear();
    EXPECT_FALSE(ulsp::core::append_json_escaped(out, "a\n", 2)); // "\n" escapes to 2 bytes
    EXPECT_EQ(out, "a");
    out.clear();
    EXPECT_TRUE(ulsp::core::append_json_escaped(out, "abc", 3));
    EXPECT_EQ(out, "abc");
}

TEST(EngineLog, OversizedRecordsAreTruncatedSoTheTotalBoundHolds) {
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    constexpr std::uint64_t cap = ulsp::core::min_log_file_bytes;
    constexpr unsigned keep = 2;
    {
        Logger log(LogConfig{.file = file, .max_file_bytes = cap, .keep_rotated = keep}, clock);
        for (int i = 0; i < 5; ++i) {
            // A short request id: the message alone must force the truncation.
            log.log(LogLevel::info, std::string(cap * 4, 'x'), "r");
        }
    }
    std::uint64_t total = 0;
    unsigned files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir.path())) {
        ++files;
        EXPECT_LE(entry.file_size(), cap) << entry.path();
        total += entry.file_size();
        // Exactly one record per file: each oversized record was kept, cut to fit.
        const std::string text = read(entry.path());
        EXPECT_EQ(std::ranges::count(text, '\n'), 1) << entry.path();
        EXPECT_TRUE(text.starts_with("{\"ts\":")) << entry.path();
        EXPECT_NE(text.find(",\"req\":\"r\",\"msg\":\"xxx"), std::string::npos) << entry.path();
        EXPECT_TRUE(text.ends_with("x\",\"truncated\":true}\n")) << entry.path();
    }
    EXPECT_EQ(files, keep + 1);
    EXPECT_LE(total, cap * (keep + 1));
}

TEST(EngineLog, CapBelowOneRecordIsAConfigError) {
    const TempDir dir;
    const FakeClock clock;
    EXPECT_THROW(Logger(LogConfig{.file = dir.path() / "x.log",
                                  .max_file_bytes = ulsp::core::min_log_file_bytes - 1},
                        clock),
                 ulsp::core::ConfigError);
}

#if !defined(_WIN32)
// What logs is in the middle of something else, often where nothing may throw.
static_assert(noexcept(std::declval<Logger&>().log(LogLevel::error, std::string_view{})));

TEST(EngineLog, AFullDiskCostsItsRecordsAndSaysSoOnceThereIsSpace) {
    if (!std::filesystem::exists("/dev/full")) {
        GTEST_SKIP() << "no /dev/full on this system";
    }
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    std::filesystem::create_symlink("/dev/full", file);
    Logger log(LogConfig{.file = file}, clock);
    log.log(LogLevel::info, "one");
    log.log(LogLevel::info, "two");
    EXPECT_EQ(log.lost(), 2U);

    std::filesystem::remove(file); // there is space again
    log.log(LogLevel::info, "three");
    log.log(LogLevel::info, "four");
    EXPECT_EQ(log.lost(), 2U) << "how many there were stays to be read";
    const std::string text = read(file);
    EXPECT_EQ(std::ranges::count(text, '\n'), 3) << text;
    EXPECT_LT(text.find("2 log records are missing here"), text.find("three")) << text;
    EXPECT_NE(text.find("four"), std::string::npos) << text;
}

TEST(EngineLog, ALogThatCannotRotateTakesNothingPastItsCapUntilItCan) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root ignores directory permissions";
    }
    for (const unsigned keep : {0U, 2U}) {
        const TempDir dir;
        const FakeClock clock;
        const auto locked = dir.path() / "locked";
        const auto file = locked / "daemon.log";
        std::filesystem::create_directory(locked);
        Logger log(LogConfig{.file = file,
                             .max_file_bytes = ulsp::core::min_log_file_bytes,
                             .keep_rotated = keep},
                   clock);
        using std::filesystem::perms;
        std::filesystem::permissions(locked, perms::owner_read | perms::owner_exec);
        for (int i = 0; i < 100; ++i) {
            log.log(LogLevel::info, std::string(100, 'x'));
        }
        std::filesystem::permissions(locked, perms::owner_all);
        EXPECT_GT(log.lost(), 0U) << keep;
        EXPECT_LE(std::filesystem::file_size(file), ulsp::core::min_log_file_bytes) << keep;
        log.log(LogLevel::info, "again");
        EXPECT_NE(read(file).find("again"), std::string::npos) << keep;
    }
}
#endif

TEST(EngineLog, RotationCapsEveryFileAndTheFileCount) {
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    constexpr std::uint64_t cap = ulsp::core::min_log_file_bytes;
    {
        Logger log(LogConfig{.file = file, .max_file_bytes = cap, .keep_rotated = 2}, clock);
        for (int i = 0; i < 400; ++i) {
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
    EXPECT_NE(read(file).find("line 399"), std::string::npos); // newest in the live file
    EXPECT_NE(read(dir.path() / "daemon.log.1").find("line"), std::string::npos);
}

TEST(EngineLog, KeepZeroRotatesByTruncation) {
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    {
        Logger log(LogConfig{.file = file,
                             .max_file_bytes = ulsp::core::min_log_file_bytes,
                             .keep_rotated = 0},
                   clock);
        for (int i = 0; i < 100; ++i) {
            log.log(LogLevel::info, "x");
        }
    }
    EXPECT_LE(std::filesystem::file_size(file), ulsp::core::min_log_file_bytes);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "daemon.log.1"));
}

TEST(EngineLog, ZeroCapIsAConfigError) {
    const TempDir dir;
    const FakeClock clock;
    EXPECT_THROW(Logger(LogConfig{.file = dir.path() / "x.log", .max_file_bytes = 0}, clock),
                 ulsp::core::ConfigError);
}

TEST(EngineLog, ARecordCutShortDoesNotTakeTheNextWithIt) {
    const TempDir dir;
    const FakeClock clock;
    const auto file = dir.path() / "daemon.log";
    std::ofstream(file, std::ios::binary) << R"({"ts":"1970-01-01T00:0)";
    Logger(LogConfig{.file = file}, clock).log(LogLevel::info, "next");
    EXPECT_NE(read(file).find("T00:0\n{\"ts\":"), std::string::npos) << read(file);
}

TEST(EngineLog, AMissingDirectoryIsAnIoError) {
    const TempDir dir;
    const FakeClock clock;
    EXPECT_THROW(Logger(LogConfig{.file = dir.path() / "missing-dir" / "x.log"}, clock),
                 ulsp::core::IoError);
}

} // namespace
