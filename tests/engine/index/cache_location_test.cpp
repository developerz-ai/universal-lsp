// Where a workspace's cache is (engine/cache/location.hpp): one directory per
// realpath, engine version and index format, and which names are a cache's.
#include "../core/temp_dir.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/error.hpp"
#include "engine/version.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

TEST(EngineCacheLocation, IsKeyedByRealpathUnderXdgCacheHome) {
    const TempDir dir;
    const fs::path root = dir.path() / "ws";
    fs::create_directories(root);
    fs::create_directory_symlink(root, dir.path() / "link");
    const cache::CacheEnv env{(dir.path() / "xdg").string(), "/home/someone", std::nullopt};
    const auto a = cache::cache_dir_for(root, env);
    EXPECT_EQ(a, cache::cache_dir_for(dir.path() / "link", env)); // one realpath, one cache
    EXPECT_EQ(a.parent_path(), dir.path() / "xdg" / "ulsp");
    const cache::CacheEnv home_only{std::nullopt, "/home/someone", std::nullopt};
    EXPECT_EQ(cache::cache_dir_for(root, home_only).parent_path(),
              fs::path("/home/someone/.cache/ulsp"));
    EXPECT_THROW(cache::cache_base({}), core::ConfigError);
}

// Every extractor version hashes the engine's: two versions in one directory
// would extract the whole repository again on every start, each in turn.
TEST(EngineCacheLocation, EveryVersionAndFormatHasADirectoryOfItsOwn) {
    const TempDir dir;
    const cache::CacheEnv env{(dir.path() / "xdg").string(), std::nullopt, std::nullopt};
    const auto own = cache::cache_dir_for(dir.path(), env);
    const auto name = cache::parse_cache_name(own.filename().string());
    ASSERT_TRUE(name.has_value()) << own;
    EXPECT_EQ(name->engine_version, version_string());
    EXPECT_EQ(name->format, cache::ulix_format);
    EXPECT_EQ(own.filename().string(),
              name->root + "-" + version_string() + "-f" + std::to_string(cache::ulix_format));
}

TEST(EngineCacheLocation, ReadsTheNamesOfEveryVersion) {
    struct Row {
        std::string_view name;
        std::string_view version;
        std::uint32_t format;
    };

    for (const auto& [text, version, format] :
         {Row{"0123456789abcdef", "", 0}, // before 1.0
          Row{"0123456789abcdef-1.0.0-f24", "1.0.0", 24},
          Row{"0123456789abcdef-2.10.3-f101", "2.10.3", 101},
          Row{"0123456789abcdef-1.1.0-rc.1-f25", "1.1.0-rc.1", 25}}) {
        const auto name = cache::parse_cache_name(text);
        ASSERT_TRUE(name.has_value()) << text;
        EXPECT_EQ(name->root, "0123456789abcdef") << text;
        EXPECT_EQ(name->engine_version, version) << text;
        EXPECT_EQ(name->format, format) << text;
    }
    for (const std::string_view text :
         {"", "plugins", "daemon.log", "0123456789abcde", "0123456789ABCDEF", "0123456789abcdef0",
          "0123456789abcdef-", "0123456789abcdef-f24", "0123456789abcdef--f24",
          "0123456789abcdef-1.0.0", "0123456789abcdef-1.0.0-f", "0123456789abcdef-1.0.0-f0",
          "0123456789abcdef-1.0.0-f2x", "0123456789abcdef-1.0.0-f24 ", "0123456789abcdef-a/b-f24",
          "0123456789abcdef.1.0.0-f24"}) {
        EXPECT_FALSE(cache::parse_cache_name(text).has_value()) << text;
    }
}

} // namespace
} // namespace ulsp::test
