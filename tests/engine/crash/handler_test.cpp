// Real crashes of a child process: the file they leave, what it says, and that the
// process still dies of what killed it.
#include "../core/temp_dir.hpp"
#include "engine/crash/files.hpp"

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <membership.h>
#include <sys/acl.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

namespace fs = std::filesystem;
using ulsp::crash::CrashFile;
using ulsp::test::TempDir;

struct Crash {
    int status = 0;
    std::string out;
    std::string err;
    std::vector<CrashFile> files;
    std::string raw; // the newest file's text
};

std::string slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

class CrashHandler : public testing::Test {
protected:
    Crash crash(const std::string& how) const {
        const auto out = scratch_.path() / "out";
        const auto err = scratch_.path() / "err";
        const std::string dir = dir_.string();
        const pid_t child = ::fork();
        if (child == 0) {
            if (std::freopen(out.c_str(), "w", stdout) == nullptr ||
                std::freopen(err.c_str(), "w", stderr) == nullptr) {
                ::_exit(126);
            }
            ::execl(CRASH_PROBE, CRASH_PROBE, dir.c_str(), how.c_str(), nullptr);
            ::_exit(127);
        }
        Crash c;
        EXPECT_EQ(::waitpid(child, &c.status, 0), child);
        c.out = slurp(out);
        c.err = slurp(err);
        c.files = ulsp::crash::read_crash_files(dir_);
        if (!c.files.empty()) {
            c.raw = slurp(dir_ / c.files.front().name);
        }
        return c;
    }

    /// The crash file names an address inside the function the probe crashed in.
    static void expect_crashing_function(const Crash& c) {
        std::uint64_t function = 0;
        std::from_chars(c.out.data(), c.out.data() + c.out.size(), function, 16);
        ASSERT_NE(function, 0U) << c.out;
        ASSERT_EQ(c.files.size(), 1U);
        EXPECT_TRUE(std::ranges::any_of(
            c.files[0].frames,
            [&](const std::string& frame) {
                std::uint64_t at = 0;
                constexpr std::uint64_t function_bytes = 2048;
                return frame != "outside" &&
                       std::from_chars(frame.data() + 2, frame.data() + frame.size(), at, 16).ec ==
                           std::errc{} &&
                       at >= function && at < function + function_bytes;
            }))
            << "function at " << c.out << c.raw;
    }

    TempDir scratch_;
    fs::path dir_ = scratch_.path() / "cache" / "ulsp" / "crashes"; // none of it exists yet
};

TEST_F(CrashHandler, ANullDereferenceLeavesAFileAndDiesOfItsSignal) {
    const Crash c = crash("null");
    ASSERT_TRUE(WIFSIGNALED(c.status));
    EXPECT_EQ(WTERMSIG(c.status), SIGSEGV);
    expect_crashing_function(c);
    const CrashFile& f = c.files[0];
    EXPECT_EQ(f.field("signal"), "SIGSEGV (11)");
    EXPECT_EQ(f.field("fault"), "0x18");
    EXPECT_EQ(f.field("process"), "cli");
    EXPECT_EQ(f.field("verb"), "probe");
    EXPECT_EQ(f.field("thread"), "probe thread");
    EXPECT_EQ(f.field("request"), "tools/call");
    EXPECT_EQ(f.field("language"), "typescript");
    EXPECT_FALSE(f.field("version").empty());
    EXPECT_FALSE(f.field("build").empty());
    EXPECT_TRUE(c.raw.starts_with("ulsp crash 1\n"));
    EXPECT_TRUE(c.raw.ends_with("end\n"));

    struct stat st {};

    ASSERT_EQ(::stat((dir_ / f.name).c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777U, 0600U);
    ASSERT_EQ(::stat(dir_.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777U, 0700U);
    // Nothing on stderr: a write there can block or die of SIGPIPE before the
    // signal ends the process. The file, and the next `ulsp status`, say it.
    EXPECT_EQ(c.err, "");
}

TEST_F(CrashHandler, AFaultInsideTheCLibraryNamesItsCaller) {
    const Crash c = crash("memcpy");
    EXPECT_EQ(WTERMSIG(c.status), SIGSEGV);
    expect_crashing_function(c);
}

TEST_F(CrashHandler, ACallThroughNullNamesItsCaller) {
    const Crash c = crash("call-null");
    EXPECT_EQ(WTERMSIG(c.status), SIGSEGV);
    expect_crashing_function(c);
}

TEST_F(CrashHandler, AnAbortNamesItsCaller) {
    const Crash c = crash("abort");
    EXPECT_EQ(WTERMSIG(c.status), SIGABRT);
    expect_crashing_function(c);
}

TEST_F(CrashHandler, AStackOverflowIsHandledOnAStackOfItsOwn) {
    const Crash c = crash("overflow");
    // macOS reports the stack's guard page as a bus error, Linux as a segfault.
#if defined(__APPLE__)
    EXPECT_EQ(WTERMSIG(c.status), SIGBUS);
#else
    EXPECT_EQ(WTERMSIG(c.status), SIGSEGV);
#endif
    expect_crashing_function(c);
}

TEST_F(CrashHandler, ASmashedStackLosesFramesNotTheFileNorTheSignal) {
    const Crash c = crash("smashed-stack");
    ASSERT_TRUE(WIFSIGNALED(c.status));
    EXPECT_EQ(WTERMSIG(c.status), SIGSEGV);
    ASSERT_EQ(c.files.size(), 1U);
    EXPECT_EQ(c.files[0].field("signal"), "SIGSEGV (11)");
    EXPECT_EQ(c.files[0].field("thread"), "probe thread");
    EXPECT_EQ(c.err, "");
}

TEST_F(CrashHandler, AnUncaughtEngineErrorSaysWhereItWasMadeAndKeepsItsMessageLocal) {
    const Crash c = crash("engine-error");
    EXPECT_EQ(WTERMSIG(c.status), SIGABRT);
    expect_crashing_function(c);
    const CrashFile& f = c.files[0];
    EXPECT_TRUE(f.field("exception").ends_with("(io)")) << c.raw;
    EXPECT_TRUE(f.field("thrown_at").starts_with("engine/src/core/owned_file.cpp:")) << c.raw;
    EXPECT_NE(c.raw.find("\nmessage: withheld (it may name a file)\n"), std::string::npos) << c.raw;
    EXPECT_EQ(f.field("message"), "") << "free text stays in the file";
    EXPECT_EQ(c.raw.find("canary"), std::string::npos) << c.raw;
    EXPECT_NE(c.err.find("zq-canary.ts"), std::string::npos) << "the terminal still says it";
}

TEST_F(CrashHandler, AStandardErrorThatNamesAPathIsWithheldToo) {
    const Crash c = crash("filesystem-error");
    EXPECT_EQ(WTERMSIG(c.status), SIGABRT);
    ASSERT_EQ(c.files.size(), 1U);
    EXPECT_EQ(c.raw.find("canary"), std::string::npos) << c.raw;
}

TEST_F(CrashHandler, AStandardLibraryMessageIsKept) {
    const Crash c = crash("std-error");
    expect_crashing_function(c);
    EXPECT_EQ(c.files[0].field("exception"), "std::out_of_range");
    EXPECT_NE(c.raw.find("\nmessage: map::at\n"), std::string::npos) << c.raw;
    EXPECT_EQ(c.files[0].field("message"), "") << "free text stays in the file";
}

TEST_F(CrashHandler, TheFirstThreadToTerminateIsTheOneRecorded) {
    const Crash c = crash("two-terminates");
    EXPECT_EQ(WTERMSIG(c.status), SIGABRT);
    ASSERT_EQ(c.files.size(), 1U);
    EXPECT_EQ(c.files[0].field("exception"), "ulsp::test::SlowToDescribe") << c.raw;
    EXPECT_EQ(c.files[0].field("thread"), "probe thread") << c.raw;
    EXPECT_NE(c.err.find("ulsp: uncaught ulsp::test::SlowToDescribe: first"), std::string::npos)
        << c.err;
}

TEST_F(CrashHandler, RunningOutOfDescriptorsDoesNotLoseTheFile) {
    const Crash c = crash("no-descriptors");
    EXPECT_EQ(WTERMSIG(c.status), SIGSEGV);
    expect_crashing_function(c);
}

TEST_F(CrashHandler, ADirectoryOthersCanWriteIsNotUsed) {
    fs::create_directories(dir_);
    fs::permissions(dir_, fs::perms::all);
    const Crash c = crash("null");
    EXPECT_EQ(WTERMSIG(c.status), SIGSEGV);
    EXPECT_TRUE(c.files.empty());
    EXPECT_EQ(c.err, "");
}

TEST_F(CrashHandler, FilesAreBoundedInNumber) {
    fs::create_directories(dir_);
    fs::permissions(dir_, fs::perms::owner_all);
    for (int i = 0; i < 25; ++i) {
        std::ofstream(dir_ / ("crash-" + std::to_string(1'000'000'000 + i) + "-7.txt")) << "x";
    }
    const Crash c = crash("null");
    EXPECT_EQ(c.files.size(), ulsp::crash::max_crash_files + 1);
    EXPECT_EQ(c.files.back().name, "crash-1000000015-7.txt");
}

#if defined(__APPLE__)
// An entry the directory passes on to new files never reaches a crash file: the
// handler gives each an empty extended ACL before writing it. A deny-only entry
// passes the check at start, so the handler is what stands between it and the
// file; an allowing one added after start gets the same treatment.
TEST_F(CrashHandler, ACrashFileInheritsNoAclEntry) {
    fs::create_directories(dir_);
    fs::permissions(dir_, fs::perms::owner_all);
    acl_t acl = ::acl_init(1);
    acl_entry_t entry = nullptr;
    acl_permset_t perms = nullptr;
    acl_flagset_t flags = nullptr;
    uuid_t everyone{};
    ASSERT_EQ(::mbr_gid_to_uuid(12, everyone), 0); // the group "everyone"
    ASSERT_EQ(::acl_create_entry(&acl, &entry), 0);
    ASSERT_EQ(::acl_set_tag_type(entry, ACL_EXTENDED_DENY), 0);
    ASSERT_EQ(::acl_set_qualifier(entry, everyone), 0);
    ASSERT_EQ(::acl_get_permset(entry, &perms), 0);
    ASSERT_EQ(::acl_add_perm(perms, ACL_WRITE_EXTATTRIBUTES), 0);
    ASSERT_EQ(::acl_set_permset(entry, perms), 0);
    ASSERT_EQ(::acl_get_flagset_np(entry, &flags), 0);
    ASSERT_EQ(::acl_add_flag_np(flags, ACL_ENTRY_FILE_INHERIT), 0);
    ASSERT_EQ(::acl_add_flag_np(flags, ACL_ENTRY_ONLY_INHERIT), 0);
    ASSERT_EQ(::acl_set_flagset_np(entry, flags), 0);
    const int set = ::acl_set_file(dir_.c_str(), ACL_TYPE_EXTENDED, acl);
    ::acl_free(acl);
    ASSERT_EQ(set, 0);

    const Crash c = crash("null");
    ASSERT_EQ(c.files.size(), 1U);
    acl_t inherited = ::acl_get_file((dir_ / c.files[0].name).c_str(), ACL_TYPE_EXTENDED);
    acl_entry_t first = nullptr;
    const bool any =
        inherited != nullptr && ::acl_get_entry(inherited, ACL_FIRST_ENTRY, &first) == 0;
    if (inherited != nullptr) {
        ::acl_free(inherited);
    }
    EXPECT_FALSE(any) << "the crash file kept an inherited ACL entry";
}
#endif

// The directory is made and checked at start (its ACL cannot be checked in a
// signal handler); a process that does not crash leaves it empty.
TEST_F(CrashHandler, AProcessThatDoesNotCrashWritesNoFile) {
    const Crash c = crash("not at all");
    EXPECT_EQ(WEXITSTATUS(c.status), 0);
    ASSERT_TRUE(fs::is_directory(dir_));
    EXPECT_TRUE(fs::is_empty(dir_));

    struct stat st {};

    ASSERT_EQ(::stat(dir_.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777U, 0700U);
}

} // namespace
