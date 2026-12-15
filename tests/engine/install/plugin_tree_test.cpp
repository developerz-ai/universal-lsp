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
              "entry 'toy-1.0.0/a\\b' has a control character or one of \\ : < > \" | ? * in its "
              "path");
    EXPECT_EQ(error_of(top_with(test::entries({{"toy-1.0.0/C:x", "x"}}))),
              "entry 'toy-1.0.0/C:x' has a control character or one of \\ : < > \" | ? * in its "
              "path");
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

TEST(EngineInstallPluginTree, TheHashIsOverTheFilesNotTheArchive) {
    const std::vector<TreeFile> files{{"plugin.lua", "return {}\n"}, {"queries/tags.scm", "(x)\n"}};
    // Same files, another order in the tar, another top directory.
    EXPECT_EQ(content_hash(read_plugin_archive(test::forge_tar(commit,
                                                               {{"queries/tags.scm", "(x)\n"},
                                                                {"plugin.lua", "return {}\n"}},
                                                               "toy-" + commit))
                               .files),
              content_hash(files));
}

// Names two filesystems would not keep apart are refused on every platform:
// the pin must mean the same files on Linux, macOS and Windows.
TEST(EngineInstallPluginTree, RefusesNamesWindowsWouldFoldOntoAnotherFile) {
    for (const std::string name :
         {"README.", "docs./x", "trailing ", "NUL", "aux.scm", "queries/COM1.scm", "lpt9", "con",
          "COM0", "nul .txt", "CONIN$", "conout$.log",
          // COM and LPT followed by a superscript one, two or three are devices too.
          "COM\xC2\xB9", "lpt\xC2\xB2.txt", "queries/com\xC2\xB3"}) {
        const std::string error = error_of(top_with(test::entries({{"toy-1.0.0/" + name, "x"}})));
        EXPECT_NE(error.find("has a name Windows cannot store"), std::string::npos)
            << name << ": " << error;
    }
    for (const std::string name : {"a<b", "a>b", "a|b", "a?b", "a*b", "a\"b"}) {
        EXPECT_NE(error_of(top_with(test::entries({{"toy-1.0.0/" + name, "x"}})))
                      .find("has a control character or one of"),
                  std::string::npos)
            << name;
    }
    // Near misses are ordinary names.
    const PluginTree tree = read_plugin_archive(top_with(
        test::entries({{"toy-1.0.0/.gitignore", ""},
                       {"toy-1.0.0/console.scm", ""},
                       {"toy-1.0.0/com10", ""},
                       {"toy-1.0.0/COM\xE2\x81\xB4", ""}}))); // superscript four names no device
    EXPECT_EQ(tree.files.size(), 5U);
}

TEST(EngineInstallPluginTree, WritesWhatTheStoreReaderReadsBack) {
    const test::TempDir dir;
    const std::vector<TreeFile> files{{"plugin.lua", std::string("a\0b\r\n", 5)},
                                      {"queries/deep/tags.scm", ""}};
    write_tree(dir.path() / "tree", files);
    EXPECT_EQ(content_hash(read_tree(dir.path() / "tree")), content_hash(files));
}

} // namespace
} // namespace ulsp::install
