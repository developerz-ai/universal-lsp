// A directory's name is a guess, what git tracks is a fact (ADR 0031): what the index
// holds, what it says it leaves out, and that the walk, the watcher and `settle` give the
// same answer while files and `.git/index` change under it.
#include "../core/temp_dir.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"
#include "git_index_writer.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace ulsp::workspace;
using Paths = std::vector<std::string>;

struct Fixture {
    ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    ulsp::core::FakeClock clock;
    ulsp::test::FakeKernel kernel;

    Fixture() { clock.advance(std::chrono::hours(24 * 365 * 100)); }

    void file(const std::string& rel, const std::string& text = "x") const {
        fs::create_directories((dir.path() / rel).parent_path());
        dir.write(rel, text);
    }

    void files(const Paths& paths) const {
        for (const std::string& path : paths) {
            file(path);
        }
    }

    void track(const Paths& paths, const Paths& submodules = {}) const {
        ulsp::test::write_git_index(dir.path(), paths, submodules);
    }

    Workspace open(const std::string& below = {}) {
        return Workspace(dir.path() / below, pool, clock, ulsp::test::fake_watcher(kernel),
                         GitEnv{dir.path() / "no-home", {}});
    }
};

Paths indexed(const Workspace& ws) {
    Paths out;
    for (const auto& file : ws.files().stored()) {
        out.push_back(file.path);
    }
    return out;
}

LeftOutReport report(const Workspace& ws) {
    return ws.left_out([](std::string_view path) { return path.ends_with(".ts"); });
}

/// "path tracked/source bring_back" per row.
Paths rows(const Workspace& ws) {
    Paths out;
    for (const LeftOut& row : report(ws).rows) {
        out.push_back(row.path + " " + std::to_string(row.tracked) + "/" +
                      std::to_string(row.source) + " " + row.bring_back);
    }
    return out;
}

TEST(EngineLeftOut, TrackedSourceIsIndexedWhateverItsDirectoryIsCalled) {
    Fixture fx;
    fx.files({"src/a.ts", "src/deps/b.ts", "build/gen.ts", "dist/old.js"});
    fx.track({"src/a.ts", "src/deps/b.ts", "build/gen.ts"});
    const Workspace ws = fx.open();
    EXPECT_EQ(indexed(ws), (Paths{"build/gen.ts", "src/a.ts", "src/deps/b.ts"}));
    EXPECT_EQ(rows(ws), (Paths{"dist/ 0/0 !/dist/"})) << "nothing git tracks, but it is said";
}

TEST(EngineLeftOut, ACommittedToolDirectoryIsReportedWithItsFiles) {
    Fixture fx;
    fx.files({"a.ts", "node_modules/x/lib.ts", "node_modules/x/LICENSE", "web/Pods/y.css",
              "api/a.pb.ts", "ios/Pods/z.m", "vendor/own.ts"});
    fx.file(".gitignore", "ios/Pods/\n");
    fx.file(".gitattributes", "*.pb.ts linguist-generated\n");
    fx.track({".gitattributes", ".gitignore", "a.ts", "api/a.pb.ts", "node_modules/x/LICENSE",
              "node_modules/x/lib.ts", "vendor/own.ts", "web/Pods/y.css"});
    const Workspace ws = fx.open();
    EXPECT_EQ(indexed(ws), (Paths{".gitattributes", ".gitignore", "a.ts", "vendor/own.ts"}));
    EXPECT_EQ(rows(ws), (Paths{"*.pb.ts 1/1 !*.pb.ts", "node_modules/ 2/1 !/node_modules/",
                               "web/Pods/ 1/0 !/web/Pods/"}))
        << "ios/Pods/ is git's own: ignored, and nothing in it tracked";
    EXPECT_EQ(report(ws).source(), 2U);
    EXPECT_TRUE(report(ws).git_problem.empty());
}

TEST(EngineLeftOut, ACopyThatGrowsLargeLeavesAndOneThatShrinksReturns) {
    Fixture fx;
    Paths tracked{"a.ts"};
    fx.files({"a.ts"});
    for (std::size_t i = 0; i < max_copied_files; ++i) {
        tracked.push_back("vendor/f" + std::to_string(i) + ".ts");
        fx.file(tracked.back());
    }
    fx.track(tracked);
    Workspace ws = fx.open();
    EXPECT_EQ(ws.files().live_count(), max_copied_files + 1);

    fx.file("vendor/one_more.ts");
    fx.kernel.path("vendor/one_more.ts");
    static_cast<void>(ws.settle());
    tracked.push_back("vendor/one_more.ts");
    fx.track(tracked);
    static_cast<void>(ws.settle());
    EXPECT_EQ(indexed(ws), (Paths{"a.ts"}));
    EXPECT_EQ(rows(ws), (Paths{"vendor/ 201/201 !/vendor/"}));

    tracked.pop_back();
    fx.track(tracked);
    static_cast<void>(ws.settle());
    EXPECT_EQ(ws.files().live_count(), max_copied_files + 2) << "the file is there, untracked";
    EXPECT_TRUE(rows(ws).empty());
}

TEST(EngineLeftOut, WhatUlspTomlSaysIsNotReported) {
    Fixture fx;
    fx.files({"a.ts", "Pods/x.ts", "node_modules/y.ts"});
    fx.file("ulsp.toml", "[index]\nexclude = [\"/Pods/\", \"!/node_modules/\"]\n");
    fx.track({"a.ts", "ulsp.toml", "Pods/x.ts", "node_modules/y.ts"});
    const Workspace ws = fx.open();
    EXPECT_EQ(indexed(ws), (Paths{"a.ts", "node_modules/y.ts", "ulsp.toml"}));
    EXPECT_TRUE(rows(ws).empty());
}

TEST(EngineLeftOut, WithoutARepositoryTheNameDecidesAndIsReported) {
    Fixture fx;
    fx.files({"a.ts", "src/deps/b.ts", "node_modules/z/i.js"});
    const Workspace ws = fx.open();
    EXPECT_EQ(indexed(ws), (Paths{"a.ts"}));
    EXPECT_EQ(rows(ws), (Paths{"node_modules/ 0/0 !/node_modules/", "src/deps/ 0/0 !/src/deps/"}));
}

TEST(EngineLeftOut, AWorkspaceBelowTheGitRootReadsTheRepositorysIndex) {
    Fixture fx;
    fx.files({"apps/api/deps/a.ts", "apps/api/Pods/b.ts", "deps/c.ts"});
    fx.track({"apps/api/deps/a.ts", "apps/api/Pods/b.ts"});
    const Workspace ws = fx.open("apps/api");
    EXPECT_EQ(indexed(ws), (Paths{"deps/a.ts"}));
    EXPECT_EQ(rows(ws), (Paths{"Pods/ 1/1 !/Pods/"}));
}

TEST(EngineLeftOut, ANewFileInATrackedDirectoryIsIndexedAtOnce) {
    Fixture fx;
    fx.files({"src/deps/b.ts"});
    fx.track({"src/deps/b.ts"});
    Workspace ws = fx.open();
    fx.file("src/deps/new.ts");
    fx.kernel.path("src/deps/new.ts");
    EXPECT_EQ(ws.settle(ws.epoch()).changed, (Paths{"src/deps/new.ts"}));
    fx.file("src/deps/sub/deep.ts");
    fx.kernel.subtree("src/deps/sub/");
    EXPECT_EQ(ws.settle(ws.epoch()).changed, (Paths{"src/deps/sub/deep.ts"}));
}

TEST(EngineLeftOut, GitAddAloneBringsADirectoryIn) {
    Fixture fx;
    fx.files({"a.ts"});
    fx.track({"a.ts"});
    Workspace ws = fx.open();
    fx.file("src/deps/b.ts");
    fx.kernel.subtree("src/");
    EXPECT_TRUE(ws.settle(ws.epoch()).changed.empty());
    EXPECT_EQ(rows(ws), (Paths{"src/deps/ 0/0 !/src/deps/"})) << "a guess until git says more";

    fx.track({"a.ts", "src/deps/b.ts"}); // no event: `.git/` is not the workspace's
    EXPECT_EQ(ws.settle(ws.epoch()).changed, (Paths{"src/deps/b.ts"}));
    EXPECT_TRUE(rows(ws).empty());
    EXPECT_EQ(fx.kernel.watched.back(), "src/deps/");

    fx.track({"a.ts"}); // `git rm --cached`
    EXPECT_EQ(ws.settle(ws.epoch()).changed, (Paths{"src/deps/b.ts"}));
    EXPECT_EQ(indexed(ws), (Paths{"a.ts"}));
    EXPECT_EQ(rows(ws), (Paths{"src/deps/ 0/0 !/src/deps/"}));
}

TEST(EngineLeftOut, AForcedAddOfAnIgnoredFileBringsThatFileIn) {
    Fixture fx;
    fx.file(".gitignore", "lib/\n");
    fx.files({"lib/a.ts", "lib/b.ts"});
    fx.track({".gitignore"});
    Workspace ws = fx.open();
    EXPECT_EQ(indexed(ws), (Paths{".gitignore"}));
    fx.track({".gitignore", "lib/a.ts"});
    EXPECT_EQ(ws.settle(ws.epoch()).changed, (Paths{"lib/a.ts"}));

    fx.file("lib/a.ts", "changed");
    fx.file("lib/b.ts", "changed");
    fx.kernel.path("lib/a.ts");
    fx.kernel.path("lib/b.ts");
    EXPECT_EQ(ws.settle(ws.epoch()).changed, (Paths{"lib/a.ts"})) << "b.ts is still ignored";
}

// Every `git status`, `git add` of an indexed file and `git commit` writes the index.
TEST(EngineLeftOut, AnIndexThatChangesNoDecisionIsNoWalk) {
    Fixture fx;
    fx.files({"a.ts", "logo.png"});
    fx.file("logo.png", std::string(8, '\0'));
    fx.track({"a.ts"});
    Workspace ws = fx.open();
    ASSERT_EQ(ws.status().full_rescans, 1U);
    fx.track({"a.ts"});
    static_cast<void>(ws.settle());
    fx.file("b.ts");
    fx.kernel.path("b.ts");
    fx.track({"a.ts", "b.ts", "logo.png"});
    static_cast<void>(ws.settle());
    EXPECT_EQ(ws.status().full_rescans, 1U);
    fx.track({"a.ts", "b.ts"}, {"extern/lib"});
    static_cast<void>(ws.settle());
    EXPECT_EQ(ws.status().full_rescans, 2U) << "a submodule decides about its directory";
}

TEST(EngineLeftOut, ALeftOutDirectoryThatGoesIsForgotten) {
    Fixture fx;
    fx.files({"a.ts", "Pods/x.ts", "api/deps/y.ts"});
    fx.track({"a.ts", "Pods/x.ts"});
    Workspace ws = fx.open();
    ASSERT_EQ(rows(ws).size(), 2U);
    fs::remove_all(fx.dir.path() / "Pods");
    fx.kernel.path("Pods");
    fs::remove_all(fx.dir.path() / "api");
    fx.kernel.subtree("api/");
    const auto version = ws.left_out_version();
    static_cast<void>(ws.settle());
    EXPECT_TRUE(rows(ws).empty());
    EXPECT_NE(ws.left_out_version(), version);
}

TEST(EngineLeftOut, AnUnreadableIndexIsSaidAndTheNamesDecide) {
    Fixture fx;
    fx.files({"a.ts", "src/deps/b.ts"});
    fx.track({"a.ts", "src/deps/b.ts"});
    std::ofstream(fx.dir.path() / ".git" / "index", std::ios::binary) << "DIRC\0\0\0\2 torn";
    Workspace ws = fx.open();
    EXPECT_EQ(indexed(ws), (Paths{"a.ts"}));
    EXPECT_EQ(rows(ws), (Paths{"src/deps/ 0/0 !/src/deps/"}));
    EXPECT_FALSE(report(ws).git_problem.empty());

    fx.track({"a.ts", "src/deps/b.ts"});
    EXPECT_EQ(ws.settle(ws.epoch()).changed, (Paths{"src/deps/b.ts"})) << "and it recovers";
    EXPECT_TRUE(report(ws).empty());

    std::ofstream(fx.dir.path() / ".git" / "index.lock", std::ios::binary) << "garbage";
    fs::rename(fx.dir.path() / ".git" / "index.lock", fx.dir.path() / ".git" / "index");
    EXPECT_TRUE(ws.settle(ws.epoch()).changed.empty()) << "what was read before stands";
    EXPECT_EQ(report(ws).git_problem, "it does not start with DIRC");
}

// A row is printed as ulsp's own words, and the repository chose the pattern in it.
TEST(EngineLeftOut, AControlCharacterOfTheRepositoryReachesNoRow) {
    Fixture fx;
    fx.files({"a.ts", "b\x7f.ts"});
    fx.file(".gitattributes", "b\x7f.ts linguist-generated\n");
    fx.track({".gitattributes", "a.ts", "b\x7f.ts"});
    EXPECT_EQ(rows(fx.open()), (Paths{"b .ts 1/1 !b .ts"}));
}

TEST(EngineLeftOut, OneRowReadsAsASentence) {
    EXPECT_EQ(describe({"vendor/", false, 39, 23, ""}), "vendor/ (39 tracked files, 23 source)");
    EXPECT_EQ(describe({"*.pb.go", true, 1, 0, ""}),
              "*.pb.go (.gitattributes; 1 tracked file, none source)");
    EXPECT_EQ(describe({"extern/", false, 0, 0, ""}), "extern/ (no file in it is tracked)");
    EXPECT_EQ(toml_line({"", false, 0, 0, "!/vendor/"}), "exclude = [\"!/vendor/\"]");
    EXPECT_EQ(toml_line({"", false, 0, 0, "!/\\[id]/vendor/"}), "exclude = ['!/\\[id]/vendor/']");
}

} // namespace
