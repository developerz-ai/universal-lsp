// A rename that changes only the case of a letter leaves one name (issue #424). `StoredNames` is
// asked on every system; the workspace needs it where the volume ignores case, and there `stat`
// still finds the old name: run on macOS and Windows, the tests of the workspace fail without it.
#include "../core/temp_dir.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"
#include "workspace/stored_names.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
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
    const auto denied_in = [&](std::string_view path) {
        return names.denied_in(tree.dir.path(), path);
    };
    EXPECT_EQ(denied_in("Src/deep/A.c"), std::nullopt);
    EXPECT_EQ(denied_in("Src/deep"), std::nullopt);
    // Where it is under another name: that directory is listed again.
    EXPECT_EQ(denied_in("Src/deep/a.c"), "Src/deep/");
    EXPECT_EQ(denied_in("Src/deep/A.cpp"), "Src/deep/");
    EXPECT_EQ(denied_in("Src/Deep/A.c"), "Src/");
    EXPECT_EQ(denied_in("src"), "");
    EXPECT_EQ(denied_in("SRC~1/deep/A.c"), "");
}

TEST(EngineStoredNames, WhatCannotBeListedIsNotDenied) {
    Tree tree;
    tree.file("a.c");
    StoredNames names;
    EXPECT_EQ(names.denied_in(tree.dir.path() / "gone", "a.c"), std::nullopt);
    EXPECT_EQ(names.denied_in(tree.dir.path(), "a.c/b.c"), std::nullopt)
        << "`stat` denies that one";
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

// Windows may report a file by its short name, a Mac one with an accent in another form.
TEST(EngineStoredNames, AChangeReportedUnderAnotherNameIsSeen) {
    Open fx;
    fx.file("src/in/a.c");
    if (!fs::exists(fx.dir.path() / "SRC")) {
        GTEST_SKIP() << "this volume tells `src` from `SRC`";
    }
    Workspace ws = fx.open(fx.dir.path());
    const std::string longer = "int a = 2;\n";
    fx.file("src/in/a.c", longer);
    fx.file("src/in/b.c");
    fx.kernel.path("src/in/A.C");
    ws.settle();
    EXPECT_EQ(Open::live(ws), (std::vector<std::string>{"src/in/a.c", "src/in/b.c"}));
    EXPECT_EQ(ws.files().stat(*ws.files().find("src/in/a.c")).size, longer.size());

    fx.file("src/in/c.c");
    fx.kernel.subtree("SRC/in/");
    ws.settle();
    EXPECT_EQ(Open::live(ws), (std::vector<std::string>{"src/in/a.c", "src/in/b.c", "src/in/c.c"}));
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
