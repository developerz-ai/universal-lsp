#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/workspace/worktree.hpp"
#include "git_repository.hpp"

#include <gtest/gtest.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::core::ConfigError;
using ulsp::test::GitRepository;
using ulsp::workspace::Checkout;
using ulsp::workspace::find_git_layout;
using ulsp::workspace::head_commit;
using ulsp::workspace::other_checkouts;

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

TEST(EngineWorktree, LinkedWorktreeResolvesCommonDir) {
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

const std::string first(40, 'a');
const std::string second(40, 'b');

/// "name commit" per checkout, the main one marked.
std::vector<std::string> others(const fs::path& root) {
    std::vector<std::string> out;
    for (const Checkout& c : other_checkouts(find_git_layout(root).value())) {
        out.push_back(c.root.filename().string() + (c.main ? " (main) " : " ") +
                      c.commit.substr(0, 1));
    }
    return out;
}

TEST(EngineWorktree, TheWorktreesOfABareRepositoryKnowEachOther) {
    const ulsp::test::TempDir dir;
    const GitRepository bare(dir.path() / "project.git");
    bare.worktree(dir.path() / "one", first);
    bare.worktree(dir.path() / "two", second);
    bare.worktree(dir.path() / "three", first);
    EXPECT_EQ(others(dir.path() / "one"), (std::vector<std::string>{"three a", "two b"}));
    EXPECT_EQ(others(dir.path() / "two"), (std::vector<std::string>{"one a", "three a"}));
}

TEST(EngineWorktree, AMainCheckoutAndItsWorktreesKnowEachOther) {
    const ulsp::test::TempDir dir;
    const GitRepository repo(dir.path() / "main" / ".git", first);
    EXPECT_TRUE(others(dir.path() / "main").empty());
    repo.worktree(dir.path() / "one", second);
    EXPECT_EQ(others(dir.path() / "main"), (std::vector<std::string>{"one b"}));
    EXPECT_EQ(others(dir.path() / "one"), (std::vector<std::string>{"main (main) a"}));
}

// git lists a worktree until `git worktree prune`: its directory may be gone, or be
// another repository by now.
TEST(EngineWorktree, AWorktreeThatIsNotThereAnyMoreIsNoCheckout) {
    const ulsp::test::TempDir dir;
    const GitRepository bare(dir.path() / "project.git");
    for (const char* name : {"one", "deleted", "taken", "broken"}) {
        bare.worktree(dir.path() / name, first);
    }
    fs::remove_all(dir.path() / "deleted");
    fs::remove_all(dir.path() / "taken");
    const GitRepository another(dir.path() / "taken" / ".git", first);
    GitRepository::write(dir.path() / "broken" / ".git", "gitdir: /nowhere\n");
    GitRepository::write(bare.git_dir() / "worktrees/empty/HEAD", "");
    EXPECT_TRUE(others(dir.path() / "one").empty());
}

TEST(EngineWorktree, HeadCommitReadsLooseAndPackedRefsAndADetachedHead) {
    const ulsp::test::TempDir dir;
    const auto commit = [&] { return head_commit(dir.path(), dir.path()); };
    EXPECT_EQ(commit(), "");
    dir.write("HEAD", first + "\n");
    EXPECT_EQ(commit(), first);
    dir.write("HEAD", "ref: refs/heads/feature/x\n");
    EXPECT_EQ(commit(), "") << "an unborn branch";
    dir.write("packed-refs", "# pack-refs with: peeled fully-peeled sorted\n" + first +
                                 " refs/heads/feature/x\n" + second + " refs/heads/main\n");
    EXPECT_EQ(commit(), first);
    fs::create_directories(dir.path() / "refs/heads/feature");
    dir.write("refs/heads/feature/x", second + "\n");
    EXPECT_EQ(commit(), second) << "a loose ref is newer than a packed one";
    dir.write("HEAD", "ref: ../../etc/passwd\n");
    EXPECT_EQ(commit(), "");
    dir.write("HEAD", "ref: refs/heads/.invalid\n"); // reftable's placeholder
    EXPECT_EQ(commit(), "");
}

} // namespace
