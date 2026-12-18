// The parts of a crash file that need no crash: formatting, reading back, the notice.
#include "../core/temp_dir.hpp"
#include "crash/record.hpp"
#include "engine/crash/build.hpp"
#include "engine/crash/files.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace crash = ulsp::crash;
namespace detail = ulsp::crash::detail;
using ulsp::test::TempDir;

std::string head(const detail::Event& event, const crash::Activity& activity) {
    detail::State state;
    state.identity << "version: 1.2.3\n";
    state.process = "daemon";
    detail::RecordText out;
    write_head(out, state, event, activity);
    return std::string(out.view());
}

TEST(CrashRecord, TimeIsUtc) {
    for (const auto& [seconds, text] :
         {std::pair<std::int64_t, std::string_view>{0, "1970-01-01T00:00:00Z"},
          {951'782'399, "2000-02-28T23:59:59Z"},
          {1'797'456'600, "2026-12-16T21:30:00Z"}}) {
        detail::RecordText out;
        detail::write_time(out, seconds);
        EXPECT_EQ(out.view(), text);
    }
}

TEST(CrashRecord, TheHeadSaysWhoWhenWhatAndWhere) {
    const std::uintptr_t fault = 0x18;
    detail::Event event{"SIGSEGV", 11, &fault, 0, 1500};
    EXPECT_EQ(head(event, {.request = "textDocument/hover", .language = "go", .thread = "t"}),
              "ulsp crash 1\nversion: 1.2.3\ntime: 1970-01-01T00:00:00Z\nuptime_ms: 1500\n"
              "signal: SIGSEGV (11)\nfault: 0x18\nprocess: daemon\nthread: t\n"
              "request: textDocument/hover\nlanguage: go\n");
}

// "canary!!" read as a pointer: eight bytes of the user's text must not be printed.
TEST(CrashRecord, AWildPointerIsNotPrinted) {
    const std::uintptr_t fault = 0x2121797261636E61;
    detail::Event event{"SIGSEGV", 11, &fault, 0, 0};
    EXPECT_NE(head(event, {}).find("fault: high\n"), std::string::npos);
}

TEST(CrashRecord, FramesAreRelativeAndForeignOnesUnnamed) {
    detail::Frames frames;
    frames.add(0x5000'1234);
    frames.add(0x7fff'0000);
    detail::RecordText out;
    write_frames(out, {.base = 0x5000'0000, .text_begin = 0x5000'1000, .text_end = 0x5000'2000},
                 frames);
    EXPECT_EQ(out.view(), "frames:\n  0x1234\n  outside\nend\n");
}

TEST(CrashRecord, TextThatDoesNotFitIsCut) {
    detail::FixedText<4> out;
    out << "abc" << std::uint64_t{56};
    EXPECT_EQ(out.view(), "abc5");
    EXPECT_EQ(std::string(out.c_str()), "abc5");
}

TEST(CrashFiles, ReadingBackKeepsOnlyWhatAHandlerWrites) {
    const auto f =
        crash::parse_crash_file("crash-1-2.txt", "ulsp crash 1\nversion: 1.2.3\nsecret: canary\n"
                                                 "message: 'canary'\nframes:\n  0x1f\n  canary\n"
                                                 "  outside\nend\n");
    EXPECT_EQ(f.field("version"), "1.2.3");
    EXPECT_EQ(f.fields.size(), 1U);
    EXPECT_EQ(f.frames, (std::vector<std::string>{"0x1f", "outside"}));
}

TEST(CrashFiles, AWindowsLineEndingReadsAsTheLineItEnds) {
    const auto f = crash::parse_crash_file(
        "crash-1-2.txt", "ulsp crash 1\r\nversion: 1.2.3\r\nframes:\r\n  0x1f\r\nend\r\n");
    EXPECT_EQ(f.field("version"), "1.2.3");
    EXPECT_EQ(f.frames, (std::vector<std::string>{"0x1f"}));
}

TEST(CrashFiles, ACrashIsToldOnce) {
    const TempDir scratch;
    const auto dir = crash::crash_dir(scratch.path());
    EXPECT_EQ(crash::new_crash_notice(dir), std::nullopt);
    EXPECT_FALSE(std::filesystem::exists(dir));
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "crash-1000000001-5.txt")
        << "ulsp crash 1\ntime: 2026-12-16T21:30:00Z\nsignal: SIGSEGV (11)\nprocess: daemon\n";
    EXPECT_EQ(crash::new_crash_notice(dir),
              "note: ulsp crashed at 2026-12-16T21:30:00Z (SIGSEGV (11), daemon); "
              "`ulsp report` packs it for a bug report");
    EXPECT_EQ(crash::new_crash_notice(dir), std::nullopt);
    std::ofstream(dir / "crash-1000000002-5.txt") << "ulsp crash 1\n";
    EXPECT_TRUE(crash::new_crash_notice(dir).has_value());
}

TEST(CrashBuild, SaysWhichBuildThisIs) {
    EXPECT_FALSE(crash::build_commit().empty());
    EXPECT_NE(crash::build_platform(), "unknown");
}

} // namespace
