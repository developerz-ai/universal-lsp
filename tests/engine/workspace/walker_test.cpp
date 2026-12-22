#include "../core/temp_dir.hpp"
#include "engine/workspace/walker.hpp"

#include <gtest/gtest.h>

#ifdef _WIN32
#include <aclapi.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;
using ulsp::core::BackgroundPool;

std::vector<std::string> paths_of(const WalkResult& result) {
    std::vector<std::string> out;
    for (const WalkedFile& f : result.files) {
        out.push_back(f.path);
    }
    return out;
}

struct Fixture {
    ulsp::test::TempDir dir;
    BackgroundPool pool{4};
    Config config;
    IgnoreLayer base{nullptr, {}};

    WalkResult run(std::string start = {}) {
        return walk(WalkSpec{dir.path(), "", std::move(start), &base, &config}, pool);
    }

    void file(const std::string& rel, const std::string& text = "x") {
        fs::create_directories((dir.path() / rel).parent_path());
        dir.write(rel, text);
    }
};

TEST(EngineWalker, FindsFilesWithStatsSortedAndSkipsDefaultsAndIgnored) {
    Fixture fx;
    fx.file("src/a.c", "hello");
    fx.file("src/b/c.h");
    fx.file("node_modules/pkg/index.js");
    fx.file("out/gen.c");
    fx.file("src/skip.log");
    fx.file(".gitignore", "out/\n*.log\n");
    const WalkResult result = fx.run();
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{".gitignore", "src/a.c", "src/b/c.h"}));
    EXPECT_EQ(result.dirs, (std::vector<std::string>{"", "src/", "src/b/"}));
    const auto& a = result.files[1];
    EXPECT_EQ(a.stat.size, 5U);
    EXPECT_GT(a.stat.mtime_ns, 0);
#ifdef _WIN32
    EXPECT_EQ(a.stat.inode, 0U); // Windows directory entries have no cheap inode.
#else
    EXPECT_NE(a.stat.inode, 0U);
#endif
    EXPECT_TRUE(result.problems.empty());
}

TEST(EngineWalker, NestedGitignoreAppliesBelowItsDirectoryOnly) {
    Fixture fx;
    fx.file("a/.gitignore", "*.tmp\n");
    fx.file("a/x.tmp");
    fx.file("a/deep/y.tmp");
    fx.file("b/z.tmp");
    const auto paths = paths_of(fx.run());
    EXPECT_EQ(paths, (std::vector<std::string>{"a/.gitignore", "b/z.tmp"}));
}

TEST(EngineWalker, SymlinkLoopsTerminateAndLinksAreNotIndexed) {
    Fixture fx;
    fx.file("real/file.c");
    fs::create_directory_symlink(fx.dir.path(), fx.dir.path() / "real" / "loop_to_root");
    fs::create_directory_symlink(fx.dir.path() / "real", fx.dir.path() / "real" / "self");
    fs::create_directories(fx.dir.path() / "m");
    fs::create_directory_symlink(fx.dir.path() / "n", fx.dir.path() / "m" / "to_n");
    fs::create_directories(fx.dir.path() / "n");
    fs::create_directory_symlink(fx.dir.path() / "m", fx.dir.path() / "n" / "to_m");
    fs::create_symlink(fx.dir.path() / "real" / "file.c", fx.dir.path() / "link.c");
    const WalkResult result = fx.run();
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"real/file.c"}));
    EXPECT_EQ(result.symlinks_skipped, 5U);
}

#ifdef _WIN32
/// Turns off the privilege to read past every permission. An administrator's Git bash has it
/// on, and so has whatever it starts: no directory is unreadable there.
void drop_backup_privilege() {
    HANDLE token = nullptr;
    ASSERT_NE(OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token), FALSE);
    const std::unique_ptr<void, decltype(&CloseHandle)> owned(token, CloseHandle);
    TOKEN_PRIVILEGES backup{};
    backup.PrivilegeCount = 1; // its Attributes are 0: disabled
    ASSERT_NE(LookupPrivilegeValueW(nullptr, L"SeBackupPrivilege", &backup.Privileges[0].Luid),
              FALSE);
    ASSERT_NE(AdjustTokenPrivileges(token, FALSE, &backup, 0, nullptr, nullptr), FALSE);
}
#endif

TEST(EngineWalker, UnreadableDirectoryIsReportedAndSkipped) {
#ifndef _WIN32
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads every directory; permissions cannot be tested";
    }
#endif
    Fixture fx;
    fx.file("ok/a.c");
    fx.file("locked/b.c");
    const auto locked = fx.dir.path() / "locked";
#ifdef _WIN32
    ASSERT_NO_FATAL_FAILURE(drop_backup_privilege());
    auto native = locked.native();
    PACL original = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    ASSERT_EQ(GetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                    nullptr, nullptr, &original, nullptr, &descriptor),
              ERROR_SUCCESS);
    const std::unique_ptr<void, decltype(&LocalFree)> saved(descriptor, LocalFree);
    ACL empty{};
    ASSERT_NE(InitializeAcl(&empty, sizeof(empty), ACL_REVISION), FALSE);
    ASSERT_EQ(SetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    nullptr, nullptr, &empty, nullptr),
              ERROR_SUCCESS);
    const WalkResult result = fx.run();
    EXPECT_EQ(
        SetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                              nullptr, nullptr, original, nullptr),
        ERROR_SUCCESS);
    const auto denied = std::system_category().message(ERROR_ACCESS_DENIED);
#else
    fs::permissions(locked, fs::perms::none);
    const WalkResult result = fx.run();
    fs::permissions(locked, fs::perms::owner_all); // let TempDir clean up
    const std::string denied = "Permission denied";
#endif
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"ok/a.c"}));
    ASSERT_EQ(result.problems.size(), 1U);
    EXPECT_EQ(result.problems[0].path, "locked/");
    EXPECT_NE(result.problems[0].reason.find(denied), std::string::npos)
        << result.problems[0].reason;
}

TEST(EngineWalker, SubtreeWalkStartsBelowTheRoot) {
    Fixture fx;
    fx.file("a/x.c");
    fx.file("a/b/y.c");
    fx.file("c/z.c");
    const WalkResult result = fx.run("a/");
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"a/b/y.c", "a/x.c"}));
    EXPECT_EQ(result.dirs, (std::vector<std::string>{"a/", "a/b/"}));
}

TEST(EngineWalker, ConfigIncludeAndExtensionsFilterFilesNotDirectories) {
    Fixture fx;
    fx.config = Config::parse("[index]\ninclude = [\"src/\"]\nextensions = [\".c\"]\n", "t", "");
    fx.file("src/a.c");
    fx.file("src/a.h");
    fx.file("docs/b.c");
    EXPECT_EQ(paths_of(fx.run()), (std::vector<std::string>{"src/a.c"}));
}

TEST(EngineWalker, MissingRootIsAProblemNotACrash) {
    BackgroundPool pool(1);
    const Config config;
    const WalkResult result =
        walk(WalkSpec{"/nonexistent/ulsp/walk/root", "", "", nullptr, &config}, pool);
    EXPECT_TRUE(result.files.empty());
    ASSERT_EQ(result.problems.size(), 1U);
}

TEST(EngineWalker, StopTokenEndsTheWalkEarly) {
    Fixture fx;
    for (int i = 0; i < 50; ++i) {
        fx.file("d" + std::to_string(i) + "/f.c");
    }
    std::stop_source stop;
    stop.request_stop();
    const WalkResult result =
        walk(WalkSpec{fx.dir.path(), "", "", &fx.base, &fx.config}, fx.pool, stop.get_token());
    EXPECT_TRUE(result.files.empty());
}

TEST(EngineWalker, StartWithoutTrailingSlashIsABug) {
    Fixture fx;
    EXPECT_THROW(static_cast<void>(fx.run("a")), ulsp::core::InvariantError);
}

} // namespace
