// Symbolic links, deliberately: the walk records none and follows none, as
// git does (it stores the link, not what it points at). So a link out of the
// root indexes nothing outside it, a link cycle cannot loop the walk, and a
// linked `.gitignore` is not an ignore source. What was skipped is counted,
// and `WorkspaceStatus::symlinks_skipped` carries the count.
#include "../core/temp_dir.hpp"
#include "engine/core/one_line.hpp"
#include "engine/watch/watcher.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/walker.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;

std::vector<std::string> paths_of(const WalkResult& result) {
    std::vector<std::string> out;
    for (const WalkedFile& f : result.files) {
        out.push_back(f.path);
    }
    return out;
}

struct Fixture {
    ulsp::test::TempDir dir;
    ulsp::test::TempDir outside;
    ulsp::core::BackgroundPool pool{2};
    Config config;
    TrackedFiles tracked;
    IgnoreLayer base{nullptr, {}};

    WalkResult run() {
        return walk(WalkSpec{dir.path(), "", {{"", &base}}, &config, &tracked}, pool);
    }
};

TEST(EngineWalkerLinks, ALinkOutOfTheRootIndexesNothingOutsideIt) {
    Fixture fx;
    fx.dir.write("in.c", "int in;");
    fx.outside.write("secret.c", "int secret;");
    fs::create_directory_symlink(fx.outside.path(), fx.dir.path() / "ext");
    fs::create_symlink(fx.outside.path() / "secret.c", fx.dir.path() / "linked.c");
    const WalkResult result = fx.run();
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"in.c"}));
    EXPECT_EQ(result.dirs, (std::vector<std::string>{""})) << "the linked directory is not walked";
    EXPECT_EQ(result.symlinks_skipped, 2U);
    EXPECT_TRUE(result.problems.empty()) << "skipping a link is a decision, not a failure";
}

TEST(EngineWalkerLinks, DanglingAndCyclicFileLinksAreSkippedQuietly) {
    Fixture fx;
    fx.dir.write("real.c", "int real;");
    fs::create_symlink("nowhere.c", fx.dir.path() / "dangling.c");
    fs::create_symlink("b.c", fx.dir.path() / "a.c");
    fs::create_symlink("a.c", fx.dir.path() / "b.c");
    const WalkResult result = fx.run();
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"real.c"}));
    EXPECT_EQ(result.symlinks_skipped, 3U);
    EXPECT_TRUE(result.problems.empty());
}

TEST(EngineWalkerLinks, ALinkedGitignoreIsNotAnIgnoreSource) {
    Fixture fx;
    fx.dir.write("a.c", "int a;");
    fx.outside.write("rules", "*.c\n");
    fs::create_symlink(fx.outside.path() / "rules", fx.dir.path() / ".gitignore");
    const WalkResult result = fx.run();
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"a.c"}));
    EXPECT_TRUE(result.problems.empty());
}

TEST(EngineWalkerLinks, TheWorkspaceNeverWatchesOrIndexesThroughALink) {
    const ulsp::test::TempDir dir;
    const ulsp::test::TempDir outside;
    ulsp::core::BackgroundPool pool{2};
    ulsp::core::FakeClock clock;
    clock.advance(std::chrono::hours(24 * 365 * 100));
    ulsp::test::FakeKernel kernel;
    dir.write("in.c", "int in;");
    outside.write("secret.c", "int secret;");
    fs::create_directory_symlink(outside.path(), dir.path() / "ext");
    Workspace ws(dir.path(), pool, clock, ulsp::test::fake_watcher(kernel),
                 GitEnv{dir.path() / "no-home", {}});
    EXPECT_EQ(ws.status().symlinks_skipped, 1U);
    EXPECT_EQ(kernel.watched, (std::vector<std::string>{""}));

    // Events that name the link, or a path through it, index nothing.
    fs::create_symlink(outside.path() / "secret.c", dir.path() / "linked.c");
    kernel.path("linked.c");
    kernel.path("ext");
    kernel.path("ext/secret.c");
    EXPECT_TRUE(ws.settle().changed.empty());
    EXPECT_EQ(ws.files().live_count(), 1U);

    // So does a file that was the index's own until its directory became a link: the
    // watch may still report the old place (a package moved out and linked back).
    fs::create_directories(dir.path() / "pkg" / "deep");
    dir.write("pkg/deep/own.c", "int own;");
    kernel.subtree("pkg/");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"pkg/deep/own.c"}));
    fs::create_directories(outside.path() / "pkg" / "deep");
    outside.write("pkg/deep/own.c", "int secret;");
    fs::remove_all(dir.path() / "pkg");
    fs::create_directory_symlink(outside.path() / "pkg", dir.path() / "pkg");
    kernel.path("pkg/deep/own.c");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"pkg/deep/own.c"})) << "removed";
    kernel.path("pkg/deep/own.c");
    kernel.subtree("pkg/deep/");
    EXPECT_TRUE(ws.settle().changed.empty());
    EXPECT_EQ(ws.files().live_count(), 1U);

    // The link replaced by a real file is an ordinary new file.
    fs::remove(dir.path() / "linked.c");
    dir.write("linked.c", "int real;");
    kernel.path("linked.c");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"linked.c"}));
}

#if !defined(_WIN32)
// The same with the kernel's own events: the watch goes with the directory.
TEST(EngineWalkerLinks, ADirectoryMovedOutAndLinkedBackIsNoLongerTheWorkspaces) {
    const ulsp::test::TempDir dir;
    const ulsp::test::TempDir outside;
    ulsp::core::BackgroundPool pool{2};
    const ulsp::core::SystemClock clock;
    fs::create_directory(dir.path() / "pkg");
    dir.write("pkg/own.c", "int own;");
    Workspace ws(dir.path(), pool, clock, ulsp::watch::make_native_watcher(dir.path()),
                 GitEnv{dir.path() / "no-home", {}});
    ASSERT_EQ(ws.files().live_count(), 1U);
    fs::rename(dir.path() / "pkg", outside.path() / "pkg");
    fs::create_directory_symlink(outside.path() / "pkg", dir.path() / "pkg");
    ws.settle();
    EXPECT_EQ(ws.files().live_count(), 0U);
    outside.write("pkg/own.c", "int secret;");
    ws.settle();
    EXPECT_EQ(ws.files().live_count(), 0U);
}

// A path is printed in every answer that names the file: one that ends lines, or
// drives a terminal, is not indexed, and the walk says so without printing it.
TEST(EngineWalkerLinks, ANameWithControlCharactersIsReportedNotIndexed) {
    const std::string forged = "a.c\nstatus: forged";
    Fixture fx;
    fx.dir.write("b.c", "int b;");
    fx.dir.write("caf\u00e9.c", "int c;");
    fx.dir.write(forged + ".c", "int f;");
    fs::create_directory(fx.dir.path() / "esc\x1b[2J");
    fx.dir.write("esc\x1b[2J/d.c", "int d;");
    const WalkResult result = fx.run();
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"b.c", "caf\u00e9.c"}));
    ASSERT_EQ(result.problems.size(), 2U);
    for (const auto& problem : result.problems) {
        EXPECT_FALSE(ulsp::core::has_control(problem.path)) << problem.path;
        EXPECT_NE(problem.reason.find("control characters"), std::string::npos);
    }

    // The watcher's way in is the same.
    ulsp::core::BackgroundPool pool{2};
    const ulsp::core::SystemClock clock;
    ulsp::test::FakeKernel kernel;
    Workspace ws(fx.dir.path(), pool, clock, ulsp::test::fake_watcher(kernel),
                 GitEnv{fx.dir.path() / "no-home", {}});
    EXPECT_EQ(ws.files().live_count(), 2U);
    kernel.path(forged + ".c");
    EXPECT_TRUE(ws.settle().changed.empty());
}

TEST(EngineWalkerLinks, AGitignoreThatIsNoPlainFileHasNoRulesAndHoldsNothing) {
    Fixture fx;
    fx.dir.write("a.c", "int a;");
    ASSERT_EQ(::mkfifo((fx.dir.path() / ".gitignore").c_str(), 0600), 0);
    fs::create_directories(fx.dir.path() / "sub" / ".gitignore");
    fx.dir.write("sub/b.c", "int b;");
    const WalkResult result = fx.run();
    EXPECT_EQ(paths_of(result), (std::vector<std::string>{"a.c", "sub/b.c"}));
    EXPECT_TRUE(result.problems.empty());
}
#endif

TEST(EngineWalkerLinks, AnOversizedGitignoreIsReportedNotRead) {
    Fixture fx;
    fx.dir.write("a.c", "int a;");
    fx.dir.write(".gitignore", "*.c\n");
    fs::resize_file(fx.dir.path() / ".gitignore", max_index_bytes + 1);
    const WalkResult result = fx.run();
    EXPECT_EQ(result.files.size(), 2U);
    ASSERT_EQ(result.problems.size(), 1U);
    EXPECT_EQ(result.problems[0].path, ".gitignore");
}

} // namespace
