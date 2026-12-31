// The files of a repository that steer the engine: read through no link, whatever happens to the
// path meanwhile, and not when they are larger than anybody writes one.
#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/workspace/defaults.hpp"
#include "workspace/read_text.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>

namespace {

namespace fs = std::filesystem;
using ulsp::workspace::read_git_rules;
using ulsp::workspace::read_own_config;

TEST(EngineReadText, AFileOfRulesIsReadBelowItsRoot) {
    const ulsp::test::TempDir dir;
    dir.write("sub/.gitignore", "*.o\n");
    fs::create_directories(dir.path() / "none" / ".gitignore");
    EXPECT_EQ(read_git_rules(dir.path(), "sub/.gitignore"), "*.o\n");
    EXPECT_EQ(read_git_rules(dir.path(), ".gitignore"), std::nullopt);
    EXPECT_EQ(read_git_rules(dir.path(), "none/.gitignore"), std::nullopt) << "a directory";
    EXPECT_EQ(read_own_config(dir.path(), "ulsp.toml"), std::nullopt);
}

TEST(EngineReadText, OneOverTheLimitIsRefusedWithItsSizeAndTheLimit) {
    const ulsp::test::TempDir dir;
    for (const std::string name : {".gitattributes", "ulsp.toml"}) {
        fs::resize_file(dir.write(name, ""), ulsp::workspace::max_index_bytes + 1);
        try {
            static_cast<void>(name == "ulsp.toml" ? read_own_config(dir.path(), name)
                                                  : read_git_rules(dir.path(), name));
            ADD_FAILURE() << name << " was read";
        } catch (const ulsp::core::IoError& e) {
            EXPECT_NE(e.problem().find("4194305 bytes, over the limit of 4194304"),
                      std::string::npos)
                << e.problem();
        }
    }
}

#if !defined(_WIN32)

/// Has `path` be a file of the workspace and a link to `outside` by turns, each put there in one
/// step, so that there is always one of the two.
class Swapped {
public:
    Swapped(const fs::path& path, const fs::path& outside)
        : swapping_([this, path, outside](const std::stop_token& stop) {
              const fs::path next = path.string() + ".next";
              while (!stop.stop_requested()) {
                  ulsp::test::spit(next, "own\n");
                  fs::rename(next, path);
                  fs::create_symlink(outside, next);
                  fs::rename(next, path);
                  ++rounds_;
              }
          }) {}

    std::uint64_t rounds() const { return rounds_; }

private:
    std::atomic<std::uint64_t> rounds_{0};
    std::jthread swapping_; // stopped and joined before the count goes
};

// A look at the path and an open of it are two things. What stands there in between was read: the
// rules, or an error that quotes them, of a file from anywhere.
TEST(EngineReadText, ALinkThatTakesTheFilesPlaceIsNeverFollowed) {
    const ulsp::test::TempDir dir;
    const ulsp::test::TempDir outside;
    const fs::path secret = outside.write("secret", "secret\n");
    dir.write(".gitignore", "own\n");
    const Swapped swapped(dir.path() / ".gitignore", secret);
    const auto read = [&](auto* reader) -> std::string {
        try {
            return reader(dir.path(), ".gitignore").value_or("");
        } catch (const ulsp::core::Error& refused) { // it was a link when it was opened
            return refused.problem();
        }
    };
    constexpr std::uint64_t enough = 2000;
    for (std::uint64_t reads = 0; reads < enough || swapped.rounds() < enough; ++reads) {
        ASSERT_EQ(read(read_git_rules).find("secret"), std::string::npos) << "read " << reads;
        ASSERT_EQ(read(read_own_config).find("secret"), std::string::npos) << "read " << reads;
    }
}

#endif

} // namespace
