#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/install/plugin_tree.hpp"
#include "plugin_archive_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace ulsp::install {
namespace {

namespace fs = std::filesystem;

const std::string commit(40, 'a');

std::string error_of(const std::string& tar) {
    try {
        (void)read_plugin_archive(tar);
    } catch (const core::IntegrityError& e) {
        return e.problem();
    }
    ADD_FAILURE() << "read without error";
    return {};
}

std::string top_with(const std::string& more) {
    return test::entries({{"toy-1.0.0/plugin.lua", "return {}\n"}}) + more + test::end_of_archive();
}

TEST(EngineInstallPluginTree, ReadsAForgeArchiveBelowItsTopDirectory) {
    const PluginTree tree = read_plugin_archive(test::forge_tar(
        commit, {{"queries/tags.scm", "(x)\n"}, {"plugin.lua", "return {}\n"}, {"README", ""}}));
    EXPECT_EQ(tree.commit, commit);
    ASSERT_EQ(tree.files.size(), 3U);
    EXPECT_EQ(tree.files[0].path, "README");
    EXPECT_EQ(tree.files[1].path, "plugin.lua");
    EXPECT_EQ(tree.files[1].bytes, "return {}\n");
    EXPECT_EQ(tree.files[2].path, "queries/tags.scm");
}

TEST(EngineInstallPluginTree, AnArchiveWithoutAPaxHeaderNamesNoCommit) {
    const PluginTree tree = read_plugin_archive(test::forge_tar("", {{"plugin.lua", "x"}}));
    EXPECT_TRUE(tree.commit.empty());
    EXPECT_EQ(tree.files.size(), 1U);
}

TEST(EngineInstallPluginTree, APaxPathOverridesTheHeaderName) {
    const std::string longer = "toy-1.0.0/" + std::string(120, 'd') + "/tags.scm";
    const PluginTree tree = read_plugin_archive(
        test::entries({{"toy-1.0.0/plugin.lua", "x"}}) +
        test::entries({{"PaxHeader", test::pax_record("path", longer)}}, 'x') +
        test::entries({{"toy-1.0.0/truncated", "(x)\n"}}) + test::end_of_archive());
    ASSERT_EQ(tree.files.size(), 2U);
    EXPECT_EQ(tree.files[0].path, std::string(120, 'd') + "/tags.scm");
    EXPECT_EQ(tree.files[0].bytes, "(x)\n");
}

TEST(EngineInstallPluginTree, RefusesEverythingThatIsNotAFileInsideTheTree) {
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/link", ""}}, '2'))),
              "entry 'toy-1.0.0/link' is a link or a special file (tar type '2')");
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/hard", ""}}, '1'))),
              "entry 'toy-1.0.0/hard' is a link or a special file (tar type '1')");
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/../../etc/passwd", "x"}}))),
              "entry 'toy-1.0.0/../../etc/passwd' leaves the plugin's directory");
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/a//b", "x"}}))),
              "entry 'toy-1.0.0/a//b' leaves the plugin's directory");
    EXPECT_EQ(error_of(test::entries({{"/etc/passwd", "x"}}) + test::end_of_archive()),
              "entry '/etc/passwd' is not a relative path");
    EXPECT_EQ(error_of(top_with(test::entries({{"other/plugin.lua", "x"}}))),
              "entry 'other/plugin.lua' is outside the archive's top-level directory "
              "'toy-1.0.0/'");
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/a\\b", "x"}}))),
              "entry 'toy-1.0.0/a\\b' has a backslash, a colon or a control character in its "
              "path");
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/C:x", "x"}}))),
              "entry 'toy-1.0.0/C:x' has a backslash, a colon or a control character in its path");
    EXPECT_EQ(error_of(test::entries({{"plugin.lua", "x"}}) + test::end_of_archive()),
              "file 'plugin.lua' is not inside a top-level directory");
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/Plugin.lua", "x"}}))),
              "'Plugin.lua' appears twice, or differs from another path only by letter case");
}

TEST(EngineInstallPluginTree, RefusesAMalformedOrOversizedArchive) {
    std::string cut = test::forge_tar(commit, {{"plugin.lua", std::string(2000, 'x')}});
    cut.resize(cut.size() - 1024 - 1536); // the entry's data runs past the end
    EXPECT_EQ(error_of(cut), "an entry runs past the end of the archive");

    std::string bad_size = test::entries({{"toy-1.0.0/plugin.lua", "x"}});
    bad_size[124] = '9';
    EXPECT_EQ(error_of(bad_size), "an entry's size field is not octal");

    test::Files many;
    for (std::size_t i = 0; i <= max_tree_files; ++i) {
        many.emplace_back("f" + std::to_string(i), "");
    }
    EXPECT_EQ(error_of(test::forge_tar(commit, many)), "it holds more than 2048 files");
}

// The lockfile's `content` is a persisted contract: this value moves only with
// a lockfile version.
TEST(EngineInstallPluginTree, ContentHashIsTheSha256OfTheSortedSha256Listing) {
    const std::vector<TreeFile> files{{"plugin.lua", "return {}\n"}, {"queries/tags.scm", "(x)\n"}};
    EXPECT_EQ(content_hash(files),
              "sha256:69f770c920f1a893e148401dea622aa529d759f618e6dc954b8a841f33f10008");
    EXPECT_NE(content_hash({{"plugin.lua", "return {}\n"}, {"queries/tags.scm", "(y)\n"}}),
              content_hash(files));
    EXPECT_NE(content_hash({{"plugin.lua", "return {}\n"}, {"queries/tags2.scm", "(x)\n"}}),
              content_hash(files));
    // The archive's framing is not part of it: same files, another top directory.
    EXPECT_EQ(content_hash(read_plugin_archive(test::forge_tar(commit,
                                                               {{"queries/tags.scm", "(x)\n"},
                                                                {"plugin.lua", "return {}\n"}},
                                                               "toy-" + commit))
                               .files),
              content_hash(files));
}

TEST(EngineInstallPluginTree, WritesAndReadsBackTheSameTree) {
    const test::TempDir dir;
    const std::vector<TreeFile> files{{"plugin.lua", std::string("a\0b\r\n", 5)},
                                      {"queries/deep/tags.scm", ""}};
    write_tree(dir.path() / "tree", files);
    const std::vector<TreeFile> back = read_tree(dir.path() / "tree");
    ASSERT_EQ(back.size(), 2U);
    EXPECT_EQ(back[0].path, "plugin.lua");
    EXPECT_EQ(back[0].bytes, files[0].bytes);
    EXPECT_EQ(back[1].path, "queries/deep/tags.scm");
    EXPECT_EQ(content_hash(back), content_hash(files));
}

#if !defined(_WIN32)
TEST(EngineInstallPluginTree, AStoredTreeHoldsNoLinks) {
    const test::TempDir dir;
    write_tree(dir.path() / "tree", {{"plugin.lua", "x"}});
    fs::create_symlink("plugin.lua", dir.path() / "tree" / "alias.lua");
    EXPECT_THROW((void)read_tree(dir.path() / "tree"), core::IntegrityError);
}
#endif

} // namespace
} // namespace ulsp::install
