// Install then uninstall of every client in homes of each usual mode, the modes
// of the directories in between, and a config directory that already was 775.
#include "installer_fixture.hpp"

#if !defined(_WIN32)
#include "core/private_dir_parent.hpp"

#include <sys/stat.h>
#include <unistd.h>

namespace {

using namespace ulsp::test::install_fixture;

constexpr mode_t home_modes[] = {0700, 0750, 0755};

unsigned mode_of(const fs::path& path) {
    struct stat info {};

    EXPECT_EQ(::lstat(path.c_str(), &info), 0) << path;
    return info.st_mode & 07777U;
}

/// The state directory stays; everything else must be as it was.
std::map<std::string, std::string> configs(const fs::path& home) {
    auto tree = snapshot(home);
    std::erase_if(tree, [](const auto& entry) { return entry.first.starts_with(".local"); });
    return tree;
}

class InstallHomeTest : public InstallFixture {
protected:
    /// Not below a directory only its owner can enter: that alone would accept
    /// every home. Each test runs in a home of its own, like one in /home.
    void use_home(std::string_view name, mode_t mode) {
        EXPECT_EQ(::chmod(open_.path().c_str(), 0755), 0);
        env_.home = open_.path() / name;
        env_.config = env_.home / ".config";
        env_.codex_home = env_.home / ".codex";
        records_ = env_.home / ".local" / "state" / "ulsp" / "install";
        EXPECT_TRUE(fs::create_directory(env_.home));
        EXPECT_EQ(::chmod(env_.home.c_str(), mode), 0);
    }

    /// Whether this machine gives its user a private group. A CI runner may not:
    /// the refusal is then what a config directory open to the group must get.
    bool private_group() const {
        struct stat info {};

        EXPECT_EQ(::lstat(open_.path().c_str(), &info), 0);
        return ulsp::core::detail::is_private_group({}, info.st_uid, info.st_gid);
    }

    ulsp::test::TempDir open_{fs::canonical("/tmp")};
};

INSTANTIATE_TEST_SUITE_P(Umask, InstallHomeTest, ulsp::test::umasks());

TEST_P(InstallHomeTest, EveryClientRoundTripsInAFreshHome) {
    const bool shared = GetParam() == 0002 && !private_group();
    for (const std::string_view client : ulsp::install::client_names()) {
        for (const mode_t mode : home_modes) {
            const auto name = std::string(client) + std::to_string(mode);
            SCOPED_TRACE(name);
            use_home(name, mode);
            const auto before = configs(env_.home);
            const auto done = ulsp::install::install_client(plan(client), records_, false);
            if (shared && mode != 0700) {
                ASSERT_FALSE(done);
                EXPECT_NE(std::string(done.error().what()).find("run `chmod g-w "),
                          std::string::npos)
                    << done.error().what();
            } else {
                ASSERT_TRUE(done) << done.error().what();
                for (const auto& [path, bytes] : snapshot(env_.home)) {
                    if (path.starts_with(".local")) {
                        EXPECT_EQ(mode_of(env_.home / path), bytes == "<dir>" ? 0700U : 0600U)
                            << path;
                    } else if (bytes == "<dir>") {
                        EXPECT_EQ(mode_of(env_.home / path), 0777U & ~GetParam())
                            << path << ": what the client would have made";
                    }
                }
            }
            uninstall(client);
            EXPECT_EQ(configs(env_.home), before);
            EXPECT_EQ(mode_of(env_.home), mode);
        }
    }
}

TEST_P(InstallHomeTest, AnExisting775ConfigDirectoryKeepsItsModeAndBytes) {
    for (const mode_t mode : home_modes) {
        SCOPED_TRACE(mode);
        use_home(std::to_string(mode), mode);
        const auto directory = env_.home / ".claude";
        spit(directory / "CLAUDE.md", "# Mine\n\nKeep this.");
        spit(env_.home / ".claude.json", "{\n  \"numStartups\": 3\n}\n");
        ASSERT_EQ(::chmod(directory.c_str(), 0775), 0);
        ASSERT_EQ(::chmod((env_.home / ".claude.json").c_str(), 0600), 0);
        const auto before = configs(env_.home);
        const auto done = ulsp::install::install_client(plan("claude"), records_, false);
        EXPECT_EQ(bool(done), mode == 0700 || private_group());
        if (!done) {
            EXPECT_NE(std::string(done.error().what()).find("run `chmod g-w " + directory.string()),
                      std::string::npos)
                << done.error().what();
        }
        EXPECT_EQ(mode_of(directory), 0775U);
        EXPECT_EQ(mode_of(env_.home / ".claude.json"), 0600U);
        uninstall("claude");
        EXPECT_EQ(configs(env_.home), before);
        EXPECT_EQ(mode_of(directory), 0775U);
    }
}

} // namespace
#endif
