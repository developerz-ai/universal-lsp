#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/lockfile.hpp"

#include <gtest/gtest.h>

namespace ulsp::plugin {
namespace {

constexpr std::string_view sha1 = "0123456789abcdef0123456789abcdef01234567";

std::string entry(std::string_view name, std::string_view git, std::string_view commit) {
    return "[plugin." + std::string(name) + "]\ngit = \"" + std::string(git) +
           "\"\nref = \"v1.2.0\"\ncommit = \"" + std::string(commit) +
           "\"\ncontent = \"sha256:" + std::string(64, 'c') + "\"\n";
}

std::string with(std::string text, std::string_view from, std::string_view to) {
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    return text.replace(at, from.size(), to);
}

std::string error_of(const std::string& text) {
    try {
        (void)parse_lockfile(text, "ulsp.lock");
    } catch (const core::ConfigError& e) {
        return e.what();
    }
    ADD_FAILURE() << "parsed without error:\n" << text;
    return {};
}

TEST(EnginePluginLockfile, ParsesPinnedPluginsSortedByName) {
    const Lockfile lock = parse_lockfile(
        "version = 1\n\n" + entry("zig-extra", "https://example.com/z.git", sha1) + "\n" +
            entry("toy-lang", "https://example.com/toy-lang.git", std::string(64, 'a')),
        "ulsp.lock");
    ASSERT_EQ(lock.plugins.size(), 2U);
    EXPECT_EQ(lock.plugins[0].name, "toy-lang");
    EXPECT_EQ(lock.plugins[0].commit, std::string(64, 'a'));
    EXPECT_EQ(lock.plugins[1].name, "zig-extra");
    EXPECT_EQ(lock.plugins[1].git, "https://example.com/z.git");
}

TEST(EnginePluginLockfile, EmptyLockHasNoPlugins) {
    EXPECT_TRUE(parse_lockfile("version = 1\n", "ulsp.lock").plugins.empty());
}

TEST(EnginePluginLockfile, RefusesWhatCouldMoveOrMislead) {
    EXPECT_EQ(error_of(entry("t", "https://x/t.git", sha1)),
              "config error at ulsp.lock:1: version must be 1 (fix: start the file with `version "
              "= 1`; a newer ulsp writes newer versions (format: "
              "engine/include/engine/plugin/lockfile.hpp))");
    EXPECT_EQ(error_of("version = 1\n" + entry("t", "git@github.com:x/t.git", sha1)),
              "config error at ulsp.lock:3: git = \"git@github.com:x/t.git\" is not an https URL "
              "(fix: pin plugins by an https:// clone URL (format: "
              "engine/include/engine/plugin/lockfile.hpp))");
    EXPECT_EQ(error_of("version = 1\n" + entry("t", "https://x/t.git", "v1.2.0")),
              "config error at ulsp.lock:5: commit = \"v1.2.0\" is not a full lowercase commit id "
              "(fix: write all 40 (or 64) hex digits; a tag or short hash can move (format: "
              "engine/include/engine/plugin/lockfile.hpp))");
    EXPECT_NE(error_of("version = 1\n" + entry("t", "https://x/t.git", sha1) + "tag = \"v1\"\n")
                  .find("unknown key 'tag' in [plugin.t]"),
              std::string::npos);
    EXPECT_NE(error_of("version = 1\n[plugins.t]\n").find("unknown table [plugins.t]"),
              std::string::npos);
    EXPECT_NE(error_of("version = 1\n[plugin.t]\ngit = \"https://x/t.git\"\n")
                  .find("[plugin.t] has no ref"),
              std::string::npos);
    EXPECT_NE(error_of("version = 1\nname = \"x\"\n").find("unknown top-level key 'name'"),
              std::string::npos);
}

TEST(EnginePluginLockfile, RefusesAContentHashOrRefItCannotCheck) {
    const std::string good = "version = 1\n" + entry("t", "https://x/t.git", sha1);
    EXPECT_EQ(error_of(with(good, "sha256:", "md5:")),
              "config error at ulsp.lock:6: content = \"md5:" + std::string(64, 'c') +
                  "\" is not sha256:<64 lowercase hex digits> (fix: run `ulsp plugin install "
                  "<git-url>` to write the entry; do not edit the hash (format: "
                  "engine/include/engine/plugin/lockfile.hpp))");
    EXPECT_NE(error_of(with(good, std::string(64, 'c'), std::string(63, 'c'))).find("content ="),
              std::string::npos);
    EXPECT_NE(error_of(with(good, "v1.2.0", "v1 && rm"))
                  .find("ref = \"v1 && rm\" is not a tag, branch or commit name"),
              std::string::npos);
    EXPECT_NE(error_of(with(good, "v1.2.0", "")).find("ref = \"\""), std::string::npos);
}

TEST(EnginePluginLockfile, PlainHttpIsForThisMachineOnly) {
    for (const std::string_view url :
         {"http://127.0.0.1:8080/o/r", "http://localhost/o/r", "http://[::1]:9/o/r"}) {
        EXPECT_EQ(
            parse_lockfile("version = 1\n" + entry("t", url, sha1), "ulsp.lock").plugins.at(0).git,
            url);
    }
    for (const std::string_view url :
         {"http://example.com/o/r", "http://127.0.0.1.evil.example/o/r", "http://localhostx/o",
          "https://", "https://x/a b", "file:///tmp/r"}) {
        EXPECT_NE(error_of("version = 1\n" + entry("t", url, sha1)).find("is not an https URL"),
                  std::string::npos)
            << url;
    }
}

TEST(EnginePluginLockfile, RendersWhatItParsesSortedAndStable) {
    Lockfile lock;
    lock.plugins.push_back({.name = "zig-extra",
                            .git = "https://example.com/z.git",
                            .ref = "main",
                            .commit = std::string(sha1),
                            .content = "sha256:" + std::string(64, 'a')});
    lock.plugins.push_back({.name = "toy-lang",
                            .git = "https://example.com/toy-lang",
                            .ref = "v1.2.0",
                            .commit = std::string(64, 'b'),
                            .content = "sha256:" + std::string(64, 'd')});
    const std::string text = render_lockfile(lock);
    EXPECT_EQ(text, "# Written by `ulsp plugin install`. Check it in; do not edit by hand.\n"
                    "version = 1\n"
                    "\n[plugin.toy-lang]\n"
                    "git = \"https://example.com/toy-lang\"\n"
                    "ref = \"v1.2.0\"\n"
                    "commit = \"" +
                        std::string(64, 'b') +
                        "\"\n"
                        "content = \"sha256:" +
                        std::string(64, 'd') +
                        "\"\n"
                        "\n[plugin.zig-extra]\n"
                        "git = \"https://example.com/z.git\"\n"
                        "ref = \"main\"\n"
                        "commit = \"" +
                        std::string(sha1) +
                        "\"\n"
                        "content = \"sha256:" +
                        std::string(64, 'a') + "\"\n");
    const Lockfile back = parse_lockfile(text, "ulsp.lock");
    ASSERT_EQ(back.plugins.size(), 2U);
    EXPECT_EQ(back.plugins[0].ref, "v1.2.0");
    EXPECT_EQ(render_lockfile(back), text);
    EXPECT_EQ(render_lockfile({}), "# Written by `ulsp plugin install`. Check it in; do not edit "
                                   "by hand.\nversion = 1\n");
}

TEST(EnginePluginLockfile, RefusesToRenderWhatWouldNotReadBack) {
    Lockfile lock;
    lock.plugins.push_back({.name = "t",
                            .git = "https://x/t\"\nevil = \"1",
                            .ref = "main",
                            .commit = std::string(sha1),
                            .content = "sha256:" + std::string(64, 'a')});
    EXPECT_THROW((void)render_lockfile(lock), core::ConfigError);
}

TEST(EnginePluginLockfile, AbsentLockfileIsNoLockfile) {
    const test::TempDir dir;
    EXPECT_FALSE(load_lockfile(dir.path()).has_value());
    dir.write("ulsp.lock", "version = 1\n" + entry("t", "https://x/t.git", sha1));
    const auto lock = load_lockfile(dir.path());
    ASSERT_TRUE(lock.has_value());
    EXPECT_EQ(lock->plugins.at(0).name, "t");
}

} // namespace
} // namespace ulsp::plugin
