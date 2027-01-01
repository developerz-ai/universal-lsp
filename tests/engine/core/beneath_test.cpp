// core/beneath.hpp: a path of the index is reached without passing a link.
#include "engine/core/beneath.hpp"
#include "engine/core/mapped_file.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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
        const auto file = MappedFile::open_beneath(dir.path(), relative);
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
    const auto file = MappedFile::open_beneath(tree.dir.path() / "in", "b/own.c");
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

#if defined(_WIN32)
// `open_beneath` looks at the path first, and a link may stand there by the time it is opened.
TEST(EngineBeneath, WhatWasOpenedIsAskedWhereItStands) {
    const Tree tree;
    const fs::path& top = tree.dir.path();
    const auto below = [&](const fs::path& root, const fs::path& path) {
        const auto file = ulsp::core::own_handle(
            ::CreateFileW((top / path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        EXPECT_TRUE(static_cast<bool>(file)) << path.string();
        return ulsp::core::opened_beneath(top / root, file.get());
    };
    EXPECT_TRUE(below("", "a/b/own.c"));
    EXPECT_FALSE(below("", "out/b/own.c")) << "a directory on the way is a link";
    fs::create_symlink(tree.outside.path() / "b" / "own.c", top / "file.c");
    EXPECT_FALSE(below("", "file.c")) << "it is one itself";
    EXPECT_TRUE(below("in", "a/b/own.c")) << "the root may be one";
    tree.dir.write("ab/own.c", "own");
    EXPECT_FALSE(below("a", "ab/own.c")) << "a name that begins alike";
    EXPECT_FALSE(ulsp::core::opened_beneath(top, nullptr)) << "Windows does not say where it is";
}
#endif

} // namespace
