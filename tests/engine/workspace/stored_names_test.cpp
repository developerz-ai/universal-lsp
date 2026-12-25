// A rename that changes only the case of a letter leaves one name (issue #424). `StoredNames` is
// asked on every system; the workspace needs it where the volume ignores case, and there `stat`
// still finds the old name: run on macOS and Windows, the last three tests fail without it.
#include "../core/temp_dir.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"
#include "workspace/stored_names.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace ulsp::workspace;
using detail::StoredNames;

struct Tree {
    ulsp::test::TempDir dir;

    void file(const std::string& rel, const std::string& text = "int a;\n") {
        fs::create_directories((dir.path() / rel).parent_path());
        dir.write(rel, text);
    }
};

TEST(EngineStoredNames, APathIsSpelledAsItsDirectoriesListIt) {
    Tree tree;
    tree.file("Src/deep/A.c");
    StoredNames names;
    EXPECT_TRUE(names.spell(tree.dir.path(), "Src/deep/A.c"));
    EXPECT_TRUE(names.spell(tree.dir.path(), "Src/deep"));
    EXPECT_FALSE(names.spell(tree.dir.path(), "Src/deep/a.c"));
    EXPECT_FALSE(names.spell(tree.dir.path(), "Src/deep/A.cpp"));
    EXPECT_FALSE(names.spell(tree.dir.path(), "Src/Deep/A.c"));
    EXPECT_FALSE(names.spell(tree.dir.path(), "src"));
}

TEST(EngineStoredNames, WhatCannotBeListedIsNotDenied) {
    Tree tree;
    tree.file("a.c");
    StoredNames names;
    EXPECT_TRUE(names.spell(tree.dir.path() / "gone", "a.c"));
    EXPECT_TRUE(names.spell(tree.dir.path(), "a.c/b.c")) << "`stat` denies that one";
}

struct Open : Tree {
    ulsp::core::BackgroundPool pool{2};
    ulsp::core::FakeClock clock;
    ulsp::test::FakeKernel kernel;

    Open() {
        clock.advance(std::chrono::hours(24 * 365 * 100)); // no file is racy
    }

    Workspace open(const fs::path& root) {
        return Workspace(root, pool, clock, ulsp::test::fake_watcher(kernel),
                         GitEnv{dir.path() / "no-home", {}}, {}, {});
    }

    static std::vector<std::string> live(const Workspace& ws) {
        std::vector<std::string> out;
        for (const auto id : ws.files().live_under(std::vector<std::string>{""})) {
            out.push_back(ws.files().path(id));
        }
        std::ranges::sort(out);
        return out;
    }
};

TEST(EngineStoredNames, AFileThatOnlyChangesCaseHasOneName) {
    Open fx;
    fx.file("a.c");
    fx.file("b.c", "int b;\n");
    Workspace ws = fx.open(fx.dir.path());
    fs::rename(fx.dir.path() / "a.c", fx.dir.path() / "A.c");
    fx.kernel.path("a.c");
    fx.kernel.path("A.c");
    ws.settle();
    EXPECT_EQ(Open::live(ws), (std::vector<std::string>{"A.c", "b.c"}));
}

TEST(EngineStoredNames, SoHaveTheFilesOfSuchADirectory) {
    Open fx;
    fx.file("src/in/a.c");
    Workspace ws = fx.open(fx.dir.path());
    fs::rename(fx.dir.path() / "src", fx.dir.path() / "Src");
    fx.kernel.subtree("src/");
    fx.kernel.subtree("Src/");
    ws.settle();
    EXPECT_EQ(Open::live(ws), (std::vector<std::string>{"Src/in/a.c"}));
}

// `cd /users/me/app` on a Mac: the root opens, and what is below it is all there.
TEST(EngineStoredNames, TheRootMayBeSpelledInAnotherCase) {
    Open fx;
    fx.file("App/a.c");
    const fs::path root = fx.dir.path() / "app";
    if (!fs::exists(root)) {
        GTEST_SKIP() << "this volume tells `app` from `App`";
    }
    Workspace ws = fx.open(root);
    fx.file("App/a.c", "int a = 2;\n");
    fx.kernel.path("a.c");
    ws.settle();
    EXPECT_EQ(Open::live(ws), (std::vector<std::string>{"a.c"}));
}

} // namespace
