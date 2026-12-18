// The parts of a crash file that need no crash: formatting, reading back, the notice.
#include "../core/temp_dir.hpp"
#include "crash/fields.hpp"
#include "crash/record.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/crash/build.hpp"
#include "engine/crash/files.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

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

// Every value has the shape of what a handler writes for its key, or it is dropped.
TEST(CrashFiles, EachFieldIsCheckedAgainstItsOwnShape) {
    using crash::detail::well_formed;
    const std::vector<std::pair<std::string_view, std::vector<std::string_view>>> good{
        {"version", {"0.5.0", "1.2.3-rc.1"}},
        {"commit", {"unknown", "abc1234", "0e2ed91fdeadbeef0e2ed91fdeadbeef0e2ed91f"}},
        {"build", {"unknown", "223735796294bbb5768df9638128c440952fd46c"}},
        {"platform", {"linux-x64", "darwin-arm64", "windows-x64", "unknown"}},
        {"time", {"2026-12-16T21:30:00Z"}},
        {"uptime_ms", {"0", "186"}},
        {"signal", {"SIGSEGV (11)", "ACCESS_VIOLATION (3221225477)"}},
        {"fault", {"0x18", "high"}},
        {"exception",
         {"std::bad_alloc", "ulsp::core::IoError (io)", "class std::out_of_range",
          "ulsp::core::CodedError<(ulsp::core::ErrorCode)3> (io)", "not a std::exception",
          "none (std::terminate called)"}},
        {"thrown_at", {"engine/src/core/owned_file.cpp:12"}},
        {"process", {"cli", "daemon", "runner", "shim"}},
        {"verb", {"report", "daemon-status"}},
        {"thread", {"main", "background worker", "workspace host"}},
        {"request", {"textDocument/hover", "tools/call", "explore"}},
        {"language", {"go", "c_sharp", "cpp"}}};
    for (const auto& [key, values] : good) {
        for (const auto value : values) {
            EXPECT_TRUE(well_formed(key, value)) << key << ": " << value;
        }
    }
    // A home path, a user's word or free text, each where a handler writes none.
    const std::vector<std::pair<std::string_view, std::string_view>> bad{
        {"version", "/home/alice/x"},
        {"version", std::string_view("0.5.0-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")},
        {"commit", "ann"},
        {"build", "home"},
        {"platform", "ann-x64"},
        {"time", "2026-12-16 21:30"},
        {"uptime_ms", "12a"},
        {"signal", "SIGSEGV"},
        {"signal", "ann (1)"},
        {"fault", "0x2121797261636E61z"},
        {"exception", "/home/alice/secret.txt"},
        {"exception", "my secret plans"},
        {"thrown_at", "/home/alice/engine/x.cpp:3"},
        {"message", "out of range"},
        {"message", "/home/alice/secret.txt"},
        {"process", "ann"},
        {"verb", "/home/alice"},
        {"thread", "/home/alice"},
        {"request", "/home/alice/secret.txt"},
        {"request", "notes/plans"},
        {"thrown_at", "engine/src/private/plans.cpp:3"},
        {"language", "/home/alice"},
        {"secret", "x"}};
    for (const auto& [key, value] : bad) {
        EXPECT_FALSE(well_formed(key, value)) << key << ": " << value;
    }
}

TEST(CrashFiles, AMessageNeverLeavesTheCrashFile) {
    const auto f =
        crash::parse_crash_file("crash-1-2.txt", "ulsp crash 1\nexception: std::out_of_range\n"
                                                 "message: /home/alice/secret.txt\nframes:\nend\n");
    EXPECT_EQ(f.field("exception"), "std::out_of_range");
    EXPECT_EQ(f.field("message"), "");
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
    ASSERT_FALSE(ulsp::core::create_private_directories(dir)); // as crash::install makes it
    std::ofstream(dir / "crash-1000000001-5.txt")
        << "ulsp crash 1\ntime: 2026-12-16T21:30:00Z\nsignal: SIGSEGV (11)\nprocess: daemon\n";
    EXPECT_EQ(crash::new_crash_notice(dir),
              "note: ulsp crashed at 2026-12-16T21:30:00Z (SIGSEGV (11), daemon); "
              "`ulsp report` packs it for a bug report");
    EXPECT_EQ(crash::new_crash_notice(dir), std::nullopt);
    std::ofstream(dir / "crash-1000000002-5.txt") << "ulsp crash 1\n";
    EXPECT_TRUE(crash::new_crash_notice(dir).has_value());
}

#if !defined(_WIN32)
TEST(CrashFiles, TheToldMarkerNeverWritesThroughALink) {
    const TempDir scratch;
    const auto dir = crash::crash_dir(scratch.path());
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    std::ofstream(scratch.path() / "victim") << "victim";
    std::filesystem::create_symlink(scratch.path() / "victim", dir / "told");
    std::ofstream(dir / "crash-1000000001-5.txt") << "ulsp crash 1\n";
    EXPECT_TRUE(crash::new_crash_notice(dir).has_value());
    std::ifstream victim(scratch.path() / "victim");
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(victim), {}), "victim");
    EXPECT_FALSE(std::filesystem::is_symlink(dir / "told"));
    EXPECT_EQ(crash::new_crash_notice(dir), std::nullopt) << "told once, through the new file";
}

// One format: what the handler names a file is what the listing accepts, and
// nothing else is a crash file, so no other name reaches a report.
TEST(CrashFiles, OnlyTheNamesAHandlerWritesAreCrashFiles) {
    for (const auto& [seconds, pid] : {std::pair<std::uint64_t, std::uint64_t>{0, 1},
                                       {1797456600, 4242},
                                       {UINT64_MAX, UINT64_MAX}}) {
        detail::FixedText<64> name;
        detail::crash_file_name(name, seconds, pid);
        EXPECT_TRUE(detail::is_crash_file_name(name.view())) << name.view();
    }
    for (const std::string_view name :
         {"crash-private-project.txt", "crash-1-2.txt.bak", "crash-01-2.txt", "crash-1-02.txt",
          "crash--2.txt", "crash-1-.txt", "crash-1-2", "crash-1-2-3.txt", "Crash-1-2.txt",
          "crash-123456789012345678901-2.txt", "crash-1.5-2.txt", "told", ""}) {
        EXPECT_FALSE(detail::is_crash_file_name(name)) << name;
    }
}

TEST(CrashFiles, ANameNotAHandlersIsNeitherListedNorPruned) {
    const TempDir scratch;
    const auto dir = crash::crash_dir(scratch.path());
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    std::ofstream(dir / "crash-private-project.txt") << "ulsp crash 1\nversion: 1.2.3\n";
    for (int i = 0; i < 12; ++i) {
        std::ofstream(dir / ("crash-10000000" + std::to_string(10 + i) + "-5.txt"))
            << "ulsp crash 1\n";
    }
    crash::prune_crash_files(dir);
    EXPECT_TRUE(std::filesystem::exists(dir / "crash-private-project.txt"));
    for (const auto& file : crash::read_crash_files(dir)) {
        EXPECT_NE(file.name, "crash-private-project.txt");
    }
}

// The crash directory swapped for a link: nothing behind it is pruned, read or told.
TEST(CrashFiles, NothingIsPrunedThroughALinkedCrashDirectory) {
    const TempDir scratch;
    const auto elsewhere = scratch.path() / "elsewhere";
    std::filesystem::create_directories(elsewhere);
    std::filesystem::permissions(elsewhere, std::filesystem::perms::owner_all);
    for (int i = 0; i < 11; ++i) {
        std::ofstream(elsewhere / ("crash-10000000" + std::to_string(10 + i) + "-5.txt"))
            << "ulsp crash 1\n";
    }
    const auto dir = crash::crash_dir(scratch.path());
    std::filesystem::create_directory_symlink(elsewhere, dir);
    crash::prune_crash_files(dir);
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(elsewhere),
                            std::filesystem::directory_iterator()),
              11);
    EXPECT_TRUE(crash::read_crash_files(dir).empty());
    EXPECT_EQ(crash::new_crash_notice(dir), std::nullopt);
    EXPECT_FALSE(std::filesystem::exists(elsewhere / "told"));
}

TEST(CrashFiles, AFullDirectoryIsPrunedToTheNewest) {
    const TempDir scratch;
    const auto dir = crash::crash_dir(scratch.path());
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    for (int i = 0; i < 12; ++i) {
        std::ofstream(dir / ("crash-10000000" + std::to_string(10 + i) + "-5.txt"))
            << "ulsp crash 1\n";
    }
    crash::prune_crash_files(dir);
    const auto files = crash::read_crash_files(dir);
    ASSERT_EQ(files.size(), crash::max_crash_files);
    EXPECT_EQ(files.front().name, "crash-1000000021-5.txt");
    EXPECT_EQ(files.back().name, "crash-1000000012-5.txt");
}

TEST(CrashFiles, NothingIsToldThroughADirectoryOthersCanWrite) {
    const TempDir scratch;
    const auto dir = crash::crash_dir(scratch.path());
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all |
                                          std::filesystem::perms::others_write);
    std::ofstream(dir / "crash-1000000001-5.txt") << "ulsp crash 1\n";
    EXPECT_EQ(crash::new_crash_notice(dir), std::nullopt);
    EXPECT_FALSE(std::filesystem::exists(dir / "told"));
}

TEST(CrashFiles, AFifoWithACrashNameIsSkippedNotWaitedOn) {
    const TempDir scratch;
    const auto dir = crash::crash_dir(scratch.path());
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    std::ofstream(dir / "crash-1000000001-5.txt") << "ulsp crash 1\nprocess: cli\n";
    // No writer will ever open it: a blocking open would hang here.
    ASSERT_EQ(::mkfifo((dir / "crash-1000000002-5.txt").c_str(), 0600), 0);
    const auto files = crash::read_crash_files(dir);
    ASSERT_EQ(files.size(), 1U);
    EXPECT_EQ(files.front().field("process"), "cli");
    EXPECT_TRUE(crash::new_crash_notice(dir).has_value()); // of the newest regular one
}
#endif

TEST(CrashTerminate, TheFirstTerminatingThreadOwnsTheRecord) {
    auto& terminating = detail::state().terminating;
    ASSERT_EQ(terminating.load(), 0U);
    EXPECT_EQ(detail::claim_termination(), detail::Termination::first);
    EXPECT_EQ(detail::claim_termination(), detail::Termination::again);
    detail::Termination second = detail::Termination::first;
    std::thread([&] { second = detail::claim_termination(); }).join();
    EXPECT_EQ(second, detail::Termination::other);
    EXPECT_EQ(terminating.load(), detail::this_thread_id()) << "the first keeps it";
    terminating.store(0);
}

#if !defined(_WIN32)
// A reader that stopped reading: the crash note must give up, not wait for it.
TEST(CrashSay, AFullPipeIsNotWaitedOn) {
    std::array<int, 2> ends{};
    ASSERT_EQ(::pipe(ends.data()), 0);
    const ulsp::core::UniqueFd reader(ends[0]);
    const ulsp::core::UniqueFd writer(ends[1]);
    const int flags = ::fcntl(writer.get(), F_GETFL);
    ASSERT_EQ(::fcntl(writer.get(), F_SETFL, flags | O_NONBLOCK), 0);
    const std::string block(4096, 'x');
    while (::write(writer.get(), block.data(), block.size()) > 0) {
    }
    ASSERT_EQ(::fcntl(writer.get(), F_SETFL, flags), 0) << "blocking again, as stderr is";
    EXPECT_FALSE(detail::say_to(writer.get(), "ulsp: crashed\n"));

    std::array<int, 2> open_ends{};
    ASSERT_EQ(::pipe(open_ends.data()), 0);
    const ulsp::core::UniqueFd open_reader(open_ends[0]);
    const ulsp::core::UniqueFd open_writer(open_ends[1]);
    // Less than any pipe holds (POSIX: at least PIPE_BUF), so it fits unread.
    EXPECT_TRUE(detail::say_to(open_writer.get(), std::string(500, 'y')));
    std::string got(501, '\0');
    EXPECT_EQ(::read(open_reader.get(), got.data(), got.size()), 500);
    EXPECT_EQ(::fcntl(open_writer.get(), F_GETFL) & O_NONBLOCK, 0) << "stderr's flags are restored";
}
#endif

#if !defined(_WIN32)
// A fault recurs when the handler returns; a signal another process sent does
// not, so it must be raised again. Darwin's SI_USER is 0x10001: positive, like a
// fault's code, and a daemon killed with SIGSEGV lived on because of it.
// A reader that has gone: the write fails with EPIPE, and the SIGPIPE it would
// raise is neither delivered (this test would die of it) nor left pending.
TEST(CrashSay, AClosedPipeRaisesNoSigpipe) {
    std::array<int, 2> ends{};
    ASSERT_EQ(::pipe(ends.data()), 0);
    ::close(ends[0]);
    const ulsp::core::UniqueFd writer(ends[1]);
    EXPECT_FALSE(detail::say_to(writer.get(), "ulsp: uncaught x\n"));
    sigset_t pending;
    sigemptyset(&pending);
    ASSERT_EQ(::sigpending(&pending), 0);
    EXPECT_EQ(sigismember(&pending, SIGPIPE), 0);
    sigset_t mask;
    ASSERT_EQ(::pthread_sigmask(SIG_SETMASK, nullptr, &mask), 0);
    EXPECT_EQ(sigismember(&mask, SIGPIPE), 0) << "the mask is as it was";
}

TEST(CrashSignal, OnlyTheKernelsFaultCodesCountAsAFault) {
    EXPECT_TRUE(detail::from_a_fault(SEGV_MAPERR));
    EXPECT_TRUE(detail::from_a_fault(SEGV_ACCERR));
    EXPECT_TRUE(detail::from_a_fault(BUS_ADRERR));
    EXPECT_TRUE(detail::from_a_fault(ILL_ILLOPC));
    EXPECT_TRUE(detail::from_a_fault(FPE_INTDIV));
    EXPECT_FALSE(detail::from_a_fault(SI_USER)) << "kill()";
    EXPECT_FALSE(detail::from_a_fault(SI_QUEUE)) << "sigqueue()";
    EXPECT_FALSE(detail::from_a_fault(0));
}
#endif

TEST(CrashBuild, SaysWhichBuildThisIs) {
    EXPECT_FALSE(crash::build_commit().empty());
    EXPECT_NE(crash::build_platform(), "unknown");
}

} // namespace
