// core/beneath.hpp: a path of the index is reached without passing a link.
#include "engine/core/beneath.hpp"
#include "engine/core/mapped_file.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace {

namespace fs = std::filesystem;
using ulsp::core::MappedFile;
using ulsp::core::stays_beneath;

struct Tree {
    ulsp::test::TempDir dir;
    ulsp::test::TempDir outside;

    Tree() {
        fs::create_directories(dir.path() / "a" / "b");
        fs::create_directories(outside.path() / "b");
        dir.write("a/b/own.c", "own");
        outside.write("b/own.c", "secret");
        fs::create_directory_symlink(outside.path(), dir.path() / "out");
        fs::create_directory_symlink("a", dir.path() / "in");
        fs::create_symlink("own.c", dir.path() / "a" / "b" / "alias.c");
    }

    std::string read(const fs::path& relative) const {
        const auto file = MappedFile::read_source_beneath(dir.path(), relative);
        return file ? std::string(file.value().view()) : "refused";
    }
};

TEST(EngineBeneath, AFileIsReadThroughPlainDirectoriesOnly) {
    const Tree tree;
    EXPECT_EQ(tree.read("a/b/own.c"), "own");
    EXPECT_EQ(tree.read("out/b/own.c"), "refused");
    EXPECT_EQ(tree.read("in/b/own.c"), "refused") << "a link that stays inside is a link";
    EXPECT_EQ(tree.read("a/b/alias.c"), "refused");
    EXPECT_EQ(tree.read("a/../a/b/own.c"), "refused");
    EXPECT_EQ(tree.read(tree.outside.path() / "b/own.c"), "refused");
    EXPECT_EQ(tree.read("a/b"), "refused");
    EXPECT_EQ(tree.read("a/none.c"), "refused");
}

TEST(EngineBeneath, TheRootItselfMayBeReachedThroughALink) {
    const Tree tree;
    const auto file = MappedFile::read_source_beneath(tree.dir.path() / "in", "b/own.c");
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(file.value().view(), "own");
}

TEST(EngineBeneath, TheWayToAnEntryIsJudgedNotTheEntry) {
    const Tree tree;
    const fs::path& root = tree.dir.path();
    EXPECT_TRUE(stays_beneath(root, "own.c"));
    EXPECT_TRUE(stays_beneath(root, "out")) << "the entry may be a link";
    EXPECT_TRUE(stays_beneath(root, "a/b/none.c"));
    EXPECT_FALSE(stays_beneath(root, "out/b/own.c"));
    EXPECT_FALSE(stays_beneath(root, "a/none/own.c"));
    EXPECT_FALSE(stays_beneath(root, "a/../../own.c"));
    EXPECT_FALSE(stays_beneath(root, root / "a/b/own.c"));
}

} // namespace
