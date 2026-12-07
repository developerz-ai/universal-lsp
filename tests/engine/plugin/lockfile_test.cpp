#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/lockfile.hpp"

#include <gtest/gtest.h>

namespace ulsp::plugin {
namespace {

constexpr std::string_view sha1 = "0123456789abcdef0123456789abcdef01234567";

std::string entry(std::string_view name, std::string_view git, std::string_view commit) {
    return "[plugin." + std::string(name) + "]\ngit = \"" + std::string(git) + "\"\ncommit = \"" +
           std::string(commit) + "\"\n";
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
              "config error at ulsp.lock:4: commit = \"v1.2.0\" is not a full lowercase commit id "
              "(fix: write all 40 (or 64) hex digits; a tag or short hash can move (format: "
              "engine/include/engine/plugin/lockfile.hpp))");
    EXPECT_NE(error_of("version = 1\n" + entry("t", "https://x/t.git", sha1) + "tag = \"v1\"\n")
                  .find("unknown key 'tag' in [plugin.t]"),
              std::string::npos);
    EXPECT_NE(error_of("version = 1\n[plugins.t]\n").find("unknown table [plugins.t]"),
              std::string::npos);
    EXPECT_NE(error_of("version = 1\n[plugin.t]\ngit = \"https://x/t.git\"\n")
                  .find("[plugin.t] has no commit"),
              std::string::npos);
    EXPECT_NE(error_of("version = 1\nname = \"x\"\n").find("unknown top-level key 'name'"),
              std::string::npos);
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
