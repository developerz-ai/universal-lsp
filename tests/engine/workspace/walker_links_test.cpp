// Symbolic links, deliberately: the walk records none and follows none, as
// git does (it stores the link, not what it points at). So a link out of the
// root indexes nothing outside it, a link cycle cannot loop the walk, and a
// linked `.gitignore` is not an ignore source. What was skipped is counted,
// and `WorkspaceStatus::symlinks_skipped` carries the count.
#include "../core/temp_dir.hpp"
#include "engine/workspace/walker.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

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
    IgnoreLayer base{nullptr, {}};

    WalkResult run() { return walk(WalkSpec{dir.path(), "", "", &base, &config}, pool); }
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

    // The link replaced by a real file is an ordinary new file.
    fs::remove(dir.path() / "linked.c");
    dir.write("linked.c", "int real;");
    kernel.path("linked.c");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"linked.c"}));
}

} // namespace
