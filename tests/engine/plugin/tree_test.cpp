// The hash that pins a plugin's files, and the reader that recomputes it over
// the store. Both are a persisted contract (docs/plugins/distribution.md).
#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/sha256.hpp"
#include "engine/plugin/tree.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace ulsp::plugin {
namespace {

namespace fs = std::filesystem;

std::string pattern(std::size_t size) {
    std::string out(size, '\0');
    for (std::size_t i = 0; i < size; ++i) {
        out[i] = static_cast<char>((i * 7 + 1) % 251);
    }
    return out;
}

std::string error_of(const fs::path& dir) {
    try {
        (void)read_tree(dir);
    } catch (const core::IntegrityError& e) {
        return e.problem();
    }
    ADD_FAILURE() << "read without error";
    return {};
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

TEST(EnginePluginSha256, MatchesThePublishedVectors) {
    EXPECT_EQ(sha256_hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(sha256_hex("abc"),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    EXPECT_EQ(sha256_hex(std::string(1'000'000, 'a')),
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

// The padding switches from one block to two at 56 bytes of tail.
TEST(EnginePluginSha256, EveryPaddingBoundary) {
    EXPECT_EQ(sha256_hex(pattern(55)),
              "0e1fd909ef91754af38bceea27478ef6ca3427023f13bf590b34b205e5e1c0fb");
    EXPECT_EQ(sha256_hex(pattern(56)),
              "d914564b0890ba0507547d978021457d00970416582fcfae4746bd6f15e1dbbe");
    EXPECT_EQ(sha256_hex(pattern(63)),
              "cf0c1d27f3afc26f75784d0eb19c153f67106833b6e4d38ed5a02cf3826f7fab");
    EXPECT_EQ(sha256_hex(pattern(64)),
              "a70bbf04e9d6b13f21dae6ee3119e2fefb8bbad9c34a142738f09089ae07bdef");
    EXPECT_EQ(sha256_hex(pattern(65)),
              "f368e8174761b102b4175797f967faffa0783bc72d5d32513b5c5dd895d0ea57");
    EXPECT_EQ(sha256_hex(pattern(119)),
              "5c413bb5eb7ba9c71811382fea17a008dcbc6ea2ad9401698d552e201d148bb8");
    EXPECT_EQ(sha256_hex(pattern(120)),
              "06e55c382ffed163d9d1c9daf4eaf73a17fb299140d535c48f87b1c4b65f61c1");
}

// This value moves only with a lockfile version.
TEST(EnginePluginTree, ContentHashIsTheSha256OfTheSortedSha256Listing) {
    const std::vector<TreeFile> files{{"plugin.lua", "return {}\n"}, {"queries/tags.scm", "(x)\n"}};
    EXPECT_EQ(content_hash(files),
              "sha256:69f770c920f1a893e148401dea622aa529d759f618e6dc954b8a841f33f10008");
    EXPECT_NE(content_hash({{"plugin.lua", "return {}\n"}, {"queries/tags.scm", "(y)\n"}}),
              content_hash(files));
    EXPECT_NE(content_hash({{"plugin.lua", "return {}\n"}, {"queries/tags2.scm", "(x)\n"}}),
              content_hash(files));
}

TEST(EnginePluginTree, ReadsATreeSortedByPath) {
    const test::TempDir dir;
    write(dir.path() / "tree" / "queries" / "deep" / "tags.scm", "");
    write(dir.path() / "tree" / "plugin.lua", std::string("a\0b\r\n", 5));
    const std::vector<TreeFile> files = read_tree(dir.path() / "tree");
    ASSERT_EQ(files.size(), 2U);
    EXPECT_EQ(files[0].path, "plugin.lua");
    EXPECT_EQ(files[0].bytes, std::string("a\0b\r\n", 5));
    EXPECT_EQ(files[1].path, "queries/deep/tags.scm");
}

TEST(EnginePluginTree, WhatIsNotATreeIsAnIntegrityErrorNotAFilesystemException) {
    const test::TempDir dir;
    EXPECT_EQ(error_of(dir.path() / "absent"),
              (dir.path() / "absent").generic_string() + " is not a directory");
    write(dir.path() / "file", "x");
    EXPECT_EQ(error_of(dir.path() / "file"),
              (dir.path() / "file").generic_string() + " is not a directory");
}

TEST(EnginePluginTree, TheSizeLimitsHoldOnDiskBeforeAFileIsRead) {
    const test::TempDir dir;
    const fs::path tree = dir.path() / "tree";
    write(tree / "plugin.lua", "x");
    write(tree / "huge.bin", "");
    fs::resize_file(tree / "huge.bin", max_tree_bytes); // sparse: one byte over with plugin.lua
    EXPECT_EQ(error_of(tree),
              tree.generic_string() + " holds more than 2048 files or 67108864 bytes");

    fs::remove(tree / "huge.bin");
    for (std::size_t i = 0; i < max_tree_files; ++i) {
        std::ofstream(tree / ("f" + std::to_string(i)));
    }
    EXPECT_EQ(error_of(tree),
              tree.generic_string() + " holds more than 2048 files or 67108864 bytes");
}

#if !defined(_WIN32)
TEST(EnginePluginTree, AStoredTreeHoldsNoLinks) {
    const test::TempDir dir;
    write(dir.path() / "tree" / "plugin.lua", "x");
    fs::create_symlink("plugin.lua", dir.path() / "tree" / "alias.lua");
    EXPECT_EQ(error_of(dir.path() / "tree"), (dir.path() / "tree").generic_string() +
                                                 " holds a link or a special file, alias.lua");
    // A link in place of the tree itself is not followed either.
    fs::create_directory_symlink(dir.path() / "tree", dir.path() / "linked");
    EXPECT_EQ(error_of(dir.path() / "linked"),
              (dir.path() / "linked").generic_string() + " is not a directory");
}
#endif

// One line of the listing per file: a path that holds a newline could spell a
// second file's line, and two different trees would hash alike.
TEST(EnginePluginTree, APathWithAControlCharacterIsNeverHashed) {
    EXPECT_THROW((void)content_hash({{"a\nb", "x"}}), core::IntegrityError);
    // The forgery itself: one file whose name spells a second file's line.
    const std::string forged = "a\n" + sha256_hex("y") + "  b";
    EXPECT_THROW((void)content_hash({{forged, "x"}}), core::IntegrityError);
    EXPECT_THROW((void)content_hash({{"tab\there", ""}}), core::IntegrityError);
    EXPECT_THROW((void)content_hash({{std::string("nul\0", 4), ""}}), core::IntegrityError);
    EXPECT_THROW((void)content_hash({{"del\x7F", ""}}), core::IntegrityError);
}

#if !defined(_WIN32)
TEST(EnginePluginTree, AStoredFileNameWithANewlineIsNotATree) {
    const test::TempDir dir;
    write(dir.path() / "tree" / "plugin.lua", "x");
    write(dir.path() / "tree" / "a\nb", "y");
    EXPECT_EQ(error_of(dir.path() / "tree"),
              (dir.path() / "tree").generic_string() +
                  " holds a file whose name has a control character");
    // In a directory name as well.
    fs::remove(dir.path() / "tree" / "a\nb");
    write(dir.path() / "tree" / "q\nr" / "tags.scm", "y");
    EXPECT_EQ(error_of(dir.path() / "tree"),
              (dir.path() / "tree").generic_string() +
                  " holds a file whose name has a control character");
}
#endif

} // namespace
} // namespace ulsp::plugin
