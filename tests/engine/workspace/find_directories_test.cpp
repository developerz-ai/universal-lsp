// Directories alone, by the rules of the walk: it is asked beside, so that the two cannot part.
#include "../core/temp_dir.hpp"
#include "engine/workspace/walker.hpp"
#include "engine/workspace/worktree.hpp"
#include "git_index_writer.hpp"
#include "git_repository.hpp"
#include "workspace/find_directories.hpp"
#include "workspace/git_rules.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;

/// Never source (engine/src/workspace/defaults.cpp), so no walk enters it.
const std::string kBeside = ".ulsp-tmp-1";

bool is_beside(std::string_view name) {
    return name == kBeside;
}

std::vector<std::string> sorted(std::vector<std::string> paths) {
    std::ranges::sort(paths);
    return paths;
}

/// By the rules on the disk, as a workspace asks it.
std::vector<std::string> walked(const fs::path& root) {
    const auto git = find_git_layout(root);
    const auto prefix = detail::prefix_for(root, git);
    const auto config = Config::load(root, prefix);
    const auto tracked = git ? read_git_index(*git) : TrackedFiles{};
    IgnoreTree tree;
    const auto* above = detail::layers_above(tree, git, GitEnv::from_environment(), prefix);
    ulsp::core::BackgroundPool pool{2};
    return walk(WalkSpec{root, prefix, {{"", above}}, &config, &tracked}, pool).dirs;
}

TEST(EngineFindDirectories, LooksWhereTheWalkGoesAndNowhereElse) {
    const ulsp::test::TempDir dir;
    const auto repo = fs::canonical(dir.path()) / "repo"; // macOS has a link in front of it
    const ulsp::test::GitRepository git(repo / ".git");
    ulsp::test::GitRepository::write(
        repo / ".git/index", ulsp::test::git_index_bytes({"app/out/kept/a.c", "app/src/b.c"}));
    dir.write("repo/.gitignore", "out/\n*.log\n");
    dir.write("repo/app/ulsp.toml", "[index]\nexclude = [\"gen/\"]\n");
    dir.write("repo/app/src/deep/.gitignore", "tmp/\n");
    for (const std::string at :
         {"", "src/", "src/deep/", "src/deep/tmp/", "out/", "out/kept/", "out/other/", "gen/",
          "node_modules/", "node_modules/pkg/", ".venv/"}) {
        fs::create_directories(repo / "app" / (at + kBeside));
    }
    for (const auto& root : {repo / "app", repo}) { // also where the workspace is a part of it
        SCOPED_TRACE(root);
        const auto found = sorted(find_directories(root, is_beside));
        const std::string app = root == repo ? "app/" : "";
        auto expected = walked(root);
        if (root == repo) {
            std::erase(expected, ""); // none was made there
        }
        std::ranges::for_each(expected, [](std::string& each) { each += kBeside; });
        EXPECT_EQ(found, sorted(expected));
        for (const std::string at : {"", "src/", "src/deep/", "out/", "out/kept/"}) {
            EXPECT_TRUE(std::ranges::binary_search(found, app + at + kBeside)) << at;
        }
        for (const std::string at : {"out/other/", "src/deep/tmp/", "node_modules/pkg/"}) {
            EXPECT_FALSE(std::ranges::binary_search(found, app + at + kBeside)) << at;
        }
    }
    EXPECT_TRUE(find_directories(repo, is_beside, [] { return true; }).empty());

    // A typo in it takes no directory away that git and the names leave in.
    dir.write("repo/app/ulsp.toml", "[index\n");
    const auto broken = sorted(find_directories(repo / "app", is_beside));
    EXPECT_TRUE(std::ranges::binary_search(broken, "src/deep/" + kBeside));
    EXPECT_FALSE(std::ranges::binary_search(broken, "node_modules/pkg/" + kBeside));
}

// Found is no reason not to look in it: whether it is entered the rules say, as for any other.
TEST(EngineFindDirectories, OneThatStandsInAnotherOfThemIsFoundToo) {
    const ulsp::test::TempDir dir;
    const auto root = fs::canonical(dir.path());
    fs::create_directories(root / "src/src/deep/src");
    fs::create_directories(root / "node_modules/src");
    const auto found =
        sorted(find_directories(root, [](std::string_view name) { return name == "src"; }));
    EXPECT_EQ(found, (std::vector<std::string>{"src", "src/src", "src/src/deep/src"}));
    const auto left_out = find_directories(
        root, [](std::string_view name) { return name == "node_modules" || name == "src"; });
    EXPECT_EQ(left_out.size(), 4U) << "it is found, and what is in it is not";
}

} // namespace
