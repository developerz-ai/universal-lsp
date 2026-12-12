#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/workspace/worktree.hpp"

#include <gtest/gtest.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <filesystem>

namespace {

namespace fs = std::filesystem;
using ulsp::core::ConfigError;
using ulsp::workspace::find_git_layout;

TEST(EngineWorktree, NoRepositoryIsNullopt) {
    const ulsp::test::TempDir dir;
    fs::create_directories(dir.path() / "a");
    // TempDir lives under the system temp dir, which is not inside a repository.
    EXPECT_FALSE(find_git_layout(dir.path() / "a").has_value());
}

TEST(EngineWorktree, PlainCheckoutFoundFromASubdirectory) {
    const ulsp::test::TempDir dir;
    fs::create_directories(dir.path() / ".git");
    fs::create_directories(dir.path() / "src" / "deep");
    const auto layout = find_git_layout(dir.path() / "src" / "deep");
    ASSERT_TRUE(layout);
    EXPECT_EQ(layout->work_root, fs::canonical(dir.path()));
    EXPECT_EQ(layout->git_dir, layout->work_root / ".git");
    EXPECT_EQ(layout->common_dir, layout->git_dir);
    EXPECT_FALSE(layout->is_linked_worktree());
}

TEST(EngineWorktree, LinkedWorktreeResolvesCommonDirAndBaseCheckout) {
    const ulsp::test::TempDir dir;
    const fs::path main = dir.path() / "main";
    const fs::path admin = main / ".git" / "worktrees" / "feature";
    fs::create_directories(admin);
    dir.write("main/.git/worktrees/feature/commondir", "../..\n");
    fs::create_directories(dir.path() / "feature");
    dir.write("feature/.git", "gitdir: " + admin.string() + "\n");

    const auto layout = find_git_layout(dir.path() / "feature");
    ASSERT_TRUE(layout);
    EXPECT_TRUE(layout->is_linked_worktree());
    EXPECT_EQ(layout->git_dir, fs::canonical(admin));
    EXPECT_EQ(layout->common_dir, fs::canonical(main / ".git"));
    EXPECT_EQ(layout->base_checkout, fs::canonical(main));
}

TEST(EngineWorktree, RelativeGitdirIsRelativeToTheWorkTree) {
    const ulsp::test::TempDir dir;
    fs::create_directories(dir.path() / "super" / ".git" / "modules" / "lib");
    fs::create_directories(dir.path() / "super" / "lib");
    dir.write("super/lib/.git", "gitdir: ../.git/modules/lib");
    const auto layout = find_git_layout(dir.path() / "super" / "lib");
    ASSERT_TRUE(layout);
    EXPECT_EQ(layout->common_dir, fs::canonical(dir.path() / "super" / ".git" / "modules" / "lib"))
        << "a submodule has no commondir: it is its own repository";
    EXPECT_FALSE(layout->is_linked_worktree());
}

TEST(EngineWorktree, InvalidCommonDirectoryFileFailsLoudly) {
    const ulsp::test::TempDir dir;
    fs::create_directories(dir.path() / "admin/commondir");
    dir.write(".git", "gitdir: admin\n");
    EXPECT_THROW(static_cast<void>(find_git_layout(dir.path())), ConfigError);
    ASSERT_TRUE(fs::remove(dir.path() / "admin/commondir"));
    dir.write("admin/commondir", "  \r\n");
    EXPECT_THROW(static_cast<void>(find_git_layout(dir.path())), ConfigError);
}

TEST(EngineWorktree, BrokenGitFileFailsLoudly) {
    const ulsp::test::TempDir dir;
    dir.write(".git", "not a pointer\n");
    EXPECT_THROW(static_cast<void>(find_git_layout(dir.path())), ConfigError);
    dir.write(".git", "gitdir: /nonexistent/ulsp/worktree\n");
    try {
        static_cast<void>(find_git_layout(dir.path()));
        FAIL() << "expected ConfigError";
    } catch (const ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("git worktree repair"), std::string::npos);
    }
}

#if !defined(_WIN32)
TEST(EngineWorktree, UnreadableGitFileIsAConfigError) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can read mode 000 files";
    }
    const ulsp::test::TempDir dir;
    const auto file = dir.write(".git", "gitdir: nowhere\n");
    fs::permissions(file, fs::perms::none);
    EXPECT_THROW(static_cast<void>(find_git_layout(dir.path())), ConfigError);
}

TEST(EngineWorktree, UnreadableCommonDirIsAConfigError) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can read mode 000 files";
    }
    const ulsp::test::TempDir dir;
    fs::create_directories(dir.path() / "admin");
    dir.write(".git", "gitdir: admin\n");
    const auto file = dir.write("admin/commondir", "../elsewhere\n");
    fs::permissions(file, fs::perms::none);
    EXPECT_THROW(static_cast<void>(find_git_layout(dir.path())), ConfigError);
}
#endif

} // namespace
