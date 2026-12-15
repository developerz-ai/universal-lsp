#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/install/plugin_install.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "install/config_lease.hpp"
#include "plugin_archive_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace ulsp::install {
namespace {

namespace fs = std::filesystem;

const std::string git = "https://forge.example/o/toy";
const std::string c1(40, '1');
const std::string c2(40, '2');

std::string by(const std::string& ref) {
    return git + "/archive/" + ref + ".tar.gz";
}

class EngineInstallPlugin : public testing::Test {
protected:
    EngineInstallPlugin() {
        fs::create_directories(env.root);
        // v1.0.0 is commit c1; the same bytes are served by commit id.
        forge.routes[by("v1.0.0")] = test::forge_archive(c1, test::plugin_files("toy"));
        forge.routes[by(c1)] = forge.routes[by("v1.0.0")];
    }

    std::string lock_text() const {
        std::ifstream in(env.root / "ulsp.lock", std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    plugin::LockedPlugin pin(const std::string& ref, const std::string& commit,
                             const test::Files& files) const {
        return {"toy", git, ref, commit, test::content_of(files)};
    }

    /// Trees in the store: its content-addressed directories, nothing else.
    std::size_t stored() const {
        std::size_t count = 0;
        std::error_code ec;
        for (fs::directory_iterator it(env.store, ec), end; !ec && it != end; it.increment(ec)) {
            count += it->path().filename().string().size() == 64 ? 1U : 0U;
        }
        return count;
    }

    /// A second repository: plugin `name`, served at HEAD from commit `commit`.
    std::string other_repo(const std::string& name, const std::string& commit,
                           const test::Files& files) {
        const std::string url = "https://forge.example/o/" + name;
        forge.routes[url + "/archive/HEAD.tar.gz"] = test::forge_archive(commit, files);
        forge.routes[url + "/archive/" + commit + ".tar.gz"] = test::forge_archive(commit, files);
        return url;
    }

    template <class E>
    std::string error_of(const std::function<void()>& run) const {
        try {
            run();
        } catch (const E& e) {
            return e.what();
        }
        ADD_FAILURE() << "no error of the expected type";
        return {};
    }

    test::TempDir dir;
    test::FakeForge forge;
    PluginEnv env{dir.path() / "project", dir.path() / "cache" / "plugins", forge.fetch(),
                  test::options()};
};

TEST_F(EngineInstallPlugin, InstallPinsCommitAndContentAndFillsTheStore) {
    EXPECT_EQ(install_plugin(env, {git, "v1.0.0"}),
              "installed toy 0.1.0 from https://forge.example/o/toy at v1.0.0 (111111111111, "
              "new)\n");
    const plugin::LockedPlugin expected = pin("v1.0.0", c1, test::plugin_files("toy"));
    EXPECT_EQ(lock_text(), plugin::render_lockfile({{expected}}));
    EXPECT_TRUE(fs::is_regular_file(plugin::store_dir(env.store, expected) / "plugin.lua"));
    EXPECT_TRUE(
        fs::is_regular_file(plugin::store_dir(env.store, expected) / "queries" / "tags.scm"));
    EXPECT_EQ(stored(), 1U); // no staging directory left behind
    EXPECT_EQ(forge.requests, std::vector<std::string>{by("v1.0.0")});
    EXPECT_EQ(list_plugins(env),
              "toy  v1.0.0  111111111111  installed  https://forge.example/o/toy\n");
}

TEST_F(EngineInstallPlugin, AnInstalledPluginLoadsWithNoFetchAtAll) {
    install_plugin(env, {git, "v1.0.0"});
    forge.requests.clear();
    const std::vector<plugin::Plugin> plugins =
        plugin::load_locked_plugins(env.root, env.store, env.options);
    ASSERT_EQ(plugins.size(), 1U);
    EXPECT_EQ(plugins[0].manifest.name, "toy");
    EXPECT_TRUE(forge.requests.empty());
}

TEST_F(EngineInstallPlugin, InstallAgainMovesThePinToTheNewRef) {
    install_plugin(env, {git, "v1.0.0"});
    EXPECT_NE(install_plugin(env, {git, "v1.0.0"}).find("unchanged"), std::string::npos);
    const test::Files v2 = test::plugin_files("toy", "(identifier) @v2\n");
    forge.routes[by("v2.0.0")] = test::forge_archive(c2, v2);
    EXPECT_NE(install_plugin(env, {git, "v2.0.0"}).find("(222222222222, was 111111111111)"),
              std::string::npos);
    EXPECT_EQ(lock_text(), plugin::render_lockfile({{pin("v2.0.0", c2, v2)}}));
}

TEST_F(EngineInstallPlugin, ARefusedPluginLeavesNoTrace) {
    forge.routes[by("bad")] =
        test::forge_archive(c2, {{"plugin.lua", "return { name = \"toy\" }\n"}});
    const std::string invalid =
        error_of<core::PluginError>([&] { install_plugin(env, {git, "bad"}); });
    // Named by its source, not by a staging directory.
    EXPECT_NE(invalid.find("https://forge.example/o/toy@222222222222/plugin.lua"),
              std::string::npos)
        << invalid;
    EXPECT_EQ(invalid.find(".stage-"), std::string::npos) << invalid;

    forge.routes[by("empty")] = test::forge_archive(c2, {{"README.md", "hi\n"}});
    EXPECT_NE(error_of<core::PluginError>([&] {
                  install_plugin(env, {git, "empty"});
              }).find("the repository has no plugin.lua at its root"),
              std::string::npos);

    // Claims `.lua`, which the official lua plugin serves.
    forge.routes[by("clash")] = test::forge_archive(
        c2, {{"plugin.lua", "return { name = \"toy\", version = \"0.1.0\", engine = \">=0.0\",\n"
                            "  languages = { { id = \"toy\", extensions = { \".lua\" } } },\n"
                            "  grammar = { official = \"lua\" } }\n"}});
    const std::string clash =
        error_of<core::PluginError>([&] { install_plugin(env, {git, "clash"}); });
    EXPECT_NE(clash.find(".lua"), std::string::npos) << clash;
    EXPECT_NE(clash.find("plugins/lua"), std::string::npos) << clash;

    EXPECT_FALSE(fs::exists(env.root / "ulsp.lock"));
    EXPECT_EQ(stored(), 0U);
}

TEST_F(EngineInstallPlugin, TheCommitComesFromTheArchiveOrFromTheRefNeverFromNowhere) {
    forge.routes[by("main")] = test::forge_archive("", test::plugin_files("toy"));
    EXPECT_NE(error_of<core::IntegrityError>([&] {
                  install_plugin(env, {git, "main"});
              }).find("does not say which commit it was cut from"),
              std::string::npos);

    forge.routes[by(c2)] = test::forge_archive("", test::plugin_files("toy"));
    install_plugin(env, {git, c2});
    EXPECT_EQ(plugin::load_lockfile(env.root)->plugins.at(0).commit, c2);

    forge.routes[by(c2)] = test::forge_archive(c1, test::plugin_files("toy"));
    EXPECT_NE(error_of<core::IntegrityError>([&] {
                  install_plugin(env, {git, c2});
              }).find("was cut from commit " + c1 + ", not " + c2),
              std::string::npos);
}

TEST_F(EngineInstallPlugin, FetchFailuresNameTheUrl) {
    EXPECT_EQ(error_of<core::IoError>([&] { install_plugin(env, {git, "v9"}); }),
              "io error at ulsp plugin: cannot fetch https://forge.example/o/toy/archive/"
              "v9.tar.gz: HTTP 404 (fix: add the route)");
    forge.routes[by("html")] = "<html>sign in</html>";
    EXPECT_NE(error_of<core::IntegrityError>([&] {
                  install_plugin(env, {git, "html"});
              }).find("is not a gzip tarball"),
              std::string::npos);
}

TEST_F(EngineInstallPlugin, ANameIsPinnedFromOneRepository) {
    install_plugin(env, {git, "v1.0.0"});
    forge.routes["https://forge.example/fork/toy/archive/HEAD.tar.gz"] =
        test::forge_archive(c2, test::plugin_files("toy"));
    EXPECT_NE(error_of<core::ConfigError>([&] {
                  install_plugin(env, {"https://forge.example/fork/toy", "HEAD"});
              }).find("ulsp.lock already pins a plugin named 'toy' from " + git),
              std::string::npos);
    EXPECT_EQ(plugin::load_lockfile(env.root)->plugins.at(0).git, git);
}

TEST_F(EngineInstallPlugin, RestoreFetchesByCommitOnlyWhatTheStoreLacks) {
    install_plugin(env, {git, "v1.0.0"});
    const std::string lock = lock_text();
    fs::remove_all(env.store); // a teammate's machine: the lockfile, no store
    forge.requests.clear();

    EXPECT_EQ(restore_plugins(env), "toy 111111111111 fetched\n");
    EXPECT_EQ(forge.requests, std::vector<std::string>{by(c1)});
    EXPECT_EQ(list_plugins(env).find("missing"), std::string::npos);

    forge.requests.clear();
    EXPECT_EQ(restore_plugins(env), "toy 111111111111 already installed\n");
    EXPECT_TRUE(forge.requests.empty());
    EXPECT_EQ(lock_text(), lock);
}

TEST_F(EngineInstallPlugin, RestoreRefusesBytesThatAreNotThePinnedOnes) {
    install_plugin(env, {git, "v1.0.0"});
    fs::remove_all(env.store);
    forge.routes[by(c1)] = test::forge_archive(c1, test::plugin_files("toy", "(evil) @x\n"));
    const std::string error = error_of<core::IntegrityError>([&] { restore_plugins(env); });
    EXPECT_NE(error.find("toy: https://forge.example/o/toy at " + c1 + " has content sha256:"),
              std::string::npos)
        << error;
    EXPECT_NE(error.find("ulsp.lock pins " + test::content_of(test::plugin_files("toy"))),
              std::string::npos)
        << error;
    EXPECT_EQ(stored(), 0U);
}

TEST_F(EngineInstallPlugin, AStoreEntryEditedAfterInstallIsReportedNotTrusted) {
    install_plugin(env, {git, "v1.0.0"});
    const fs::path stored_dir =
        plugin::store_dir(env.store, pin("v1.0.0", c1, test::plugin_files("toy")));
    std::ofstream(stored_dir / "queries" / "tags.scm", std::ios::binary) << "(edited)\n";
    EXPECT_EQ(list_plugins(env),
              "toy  v1.0.0  111111111111  modified  https://forge.example/o/toy\n");
    EXPECT_NE(error_of<core::IntegrityError>([&] {
                  restore_plugins(env);
              }).find("it was edited after install"),
              std::string::npos);
    EXPECT_THROW(install_plugin(env, {git, "v1.0.0"}), core::IntegrityError);

    fs::remove_all(stored_dir);
    EXPECT_EQ(list_plugins(env),
              "toy  v1.0.0  111111111111  missing  https://forge.example/o/toy\n");
}

TEST_F(EngineInstallPlugin, UpdateFollowsARefThatMoved) {
    forge.routes[by("main")] = forge.routes[by("v1.0.0")];
    install_plugin(env, {git, "main"});
    EXPECT_EQ(update_plugins(env, ""), "toy is up to date at main (111111111111)\n");

    const test::Files next = test::plugin_files("toy", "(identifier) @next\n");
    forge.routes[by("main")] = test::forge_archive(c2, next);
    EXPECT_EQ(update_plugins(env, "toy"),
              "updated toy to 0.1.0 at main (111111111111 -> 222222222222)\n");
    EXPECT_EQ(lock_text(), plugin::render_lockfile({{pin("main", c2, next)}}));
    EXPECT_EQ(list_plugins(env).find("installed") != std::string::npos, true);
}

TEST_F(EngineInstallPlugin, UpdateNeverMovesACommitPinOrAcceptsARewrittenCommit) {
    install_plugin(env, {git, c1});
    forge.requests.clear();
    EXPECT_EQ(update_plugins(env, ""),
              "toy is pinned to a commit; `ulsp plugin install https://forge.example/o/toy@<ref>` "
              "moves it\n");
    EXPECT_TRUE(forge.requests.empty());

    install_plugin(env, {git, "v1.0.0"});
    forge.routes[by("v1.0.0")] = test::forge_archive(c1, test::plugin_files("toy", "(evil) @x\n"));
    EXPECT_NE(error_of<core::IntegrityError>([&] {
                  update_plugins(env, "");
              }).find("ulsp.lock pins " + test::content_of(test::plugin_files("toy"))),
              std::string::npos);
}

TEST_F(EngineInstallPlugin, UpdateRefusesARenamedPluginAndAnUnknownName) {
    install_plugin(env, {git, "v1.0.0"});
    const std::string before = lock_text();
    forge.routes[by("v1.0.0")] = test::forge_archive(c2, test::plugin_files("toy2"));
    EXPECT_NE(error_of<core::PluginError>([&] {
                  update_plugins(env, "");
              }).find("the plugin is now named 'toy2', ulsp.lock pins it as 'toy'"),
              std::string::npos);
    EXPECT_EQ(lock_text(), before);
    EXPECT_NE(error_of<core::ConfigError>([&] {
                  update_plugins(env, "nope");
              }).find("ulsp.lock pins no plugin named 'nope'"),
              std::string::npos);
}

TEST_F(EngineInstallPlugin, RemoveUnpinsAndLeavesTheSharedStore) {
    install_plugin(env, {git, "v1.0.0"});
    EXPECT_EQ(remove_plugin(env, "toy"), "removed toy from ulsp.lock\n");
    EXPECT_EQ(lock_text(), plugin::render_lockfile({}));
    EXPECT_EQ(stored(), 1U);
    EXPECT_EQ(list_plugins(env), "ulsp.lock pins no plugins\n");
    EXPECT_THROW(remove_plugin(env, "toy"), core::ConfigError);
}

TEST_F(EngineInstallPlugin, CommandsThatNeedALockfileSayWhereTheyLooked) {
    for (const auto& run : std::vector<std::function<void()>>{[&] { restore_plugins(env); },
                                                              [&] { update_plugins(env, ""); },
                                                              [&] { remove_plugin(env, "toy"); }}) {
        EXPECT_NE(error_of<core::ConfigError>(run).find("there is no ulsp.lock in " +
                                                        env.root.generic_string()),
                  std::string::npos);
    }
    EXPECT_EQ(list_plugins(env), "ulsp.lock pins no plugins\n");
}

TEST_F(EngineInstallPlugin, TwoPinnedPluginsMustNotClashWithEachOther) {
    install_plugin(env, {git, "v1.0.0"});
    // Another repository, another name, the same `.toy` extension.
    const std::string other = "https://forge.example/o/other";
    forge.routes[other + "/archive/HEAD.tar.gz"] = test::forge_archive(
        c2, {{"plugin.lua", "return { name = \"other\", version = \"0.1.0\", engine = \">=0.0\",\n"
                            "  languages = { { id = \"other\", extensions = { \".toy\" } } },\n"
                            "  grammar = { official = \"lua\" } }\n"}});
    EXPECT_NE(
        error_of<core::PluginError>([&] { install_plugin(env, {other, "HEAD"}); }).find(".toy"),
        std::string::npos);
    EXPECT_EQ(plugin::load_lockfile(env.root)->plugins.size(), 1U);
}

TEST_F(EngineInstallPlugin, InstallRefusesOtherBytesForACommitAlreadyPinned) {
    install_plugin(env, {git, "v1.0.0"});
    const std::string before = lock_text();
    forge.routes[by("v1.0.0")] = test::forge_archive(c1, test::plugin_files("toy", "(evil) @x\n"));
    const std::string error =
        error_of<core::IntegrityError>([&] { install_plugin(env, {git, "v1.0.0"}); });
    EXPECT_NE(error.find("toy: https://forge.example/o/toy at " + c1 + " has content sha256:"),
              std::string::npos)
        << error;
    EXPECT_EQ(lock_text(), before);
    EXPECT_EQ(stored(), 1U);
}

TEST_F(EngineInstallPlugin, OneMutatingCommandPerProjectAtATime) {
    install_plugin(env, {git, "v1.0.0"});
    const std::string before = lock_text();
    {
        const ConfigLease held(plugin_lease_path(env), ConfigLease::Mode::client);
        ASSERT_TRUE(held.valid());
        forge.requests.clear();
        for (const auto& run : std::vector<std::function<void()>>{
                 [&] { install_plugin(env, {git, "v1.0.0"}); }, [&] { restore_plugins(env); },
                 [&] { update_plugins(env, ""); }, [&] { remove_plugin(env, "toy"); }}) {
            EXPECT_NE(
                error_of<core::ConfigError>(run).find("another `ulsp plugin` command is changing " +
                                                      (env.root / "ulsp.lock").generic_string()),
                std::string::npos);
        }
        EXPECT_TRUE(forge.requests.empty()); // refused before any fetch
        EXPECT_EQ(lock_text(), before);
        EXPECT_NE(list_plugins(env).find("installed"), std::string::npos); // reading is free
    }
    EXPECT_EQ(remove_plugin(env, "toy"), "removed toy from ulsp.lock\n");
    // Another project is another lease.
    PluginEnv elsewhere = env;
    elsewhere.root = dir.path() / "elsewhere";
    EXPECT_NE(plugin_lease_path(elsewhere), plugin_lease_path(env));
}

// A pin the store lacks cannot be checked for clashes, so nothing is added beside it.
TEST_F(EngineInstallPlugin, InstallNeedsEveryOtherPinInTheStore) {
    install_plugin(env, {git, "v1.0.0"});
    const std::string before = lock_text();
    fs::remove_all(env.store);
    const std::string other = other_repo(
        "other", c2,
        {{"plugin.lua", "return { name = \"other\", version = \"0.1.0\", engine = \">=0.0\",\n"
                        "  languages = { { id = \"other\", extensions = { \".toy\" } } },\n"
                        "  grammar = { official = \"lua\" } }\n"}});
    const std::string error =
        error_of<core::PluginError>([&] { install_plugin(env, {other, "HEAD"}); });
    EXPECT_NE(error.find("plugin 'toy'"), std::string::npos) << error;
    EXPECT_NE(error.find("is pinned but not in the plugin store"), std::string::npos) << error;
    EXPECT_EQ(lock_text(), before);
    EXPECT_EQ(stored(), 0U);
}

#if !defined(_WIN32)
TEST_F(EngineInstallPlugin, AProjectRootThatCannotBeWrittenPublishesNothing) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes anywhere";
    }
    fs::permissions(env.root, fs::perms::owner_read | fs::perms::owner_exec);
    EXPECT_THROW(install_plugin(env, {git, "v1.0.0"}), core::IoError);
    fs::permissions(env.root, fs::perms::owner_all);
    EXPECT_EQ(stored(), 0U);
    EXPECT_FALSE(fs::exists(env.root / "ulsp.lock"));
}
#endif

TEST_F(EngineInstallPlugin, RestoreChecksTheNameOfATreeAlreadyInTheStore) {
    install_plugin(env, {git, "v1.0.0"});
    // The same tree, pinned under a name its manifest does not carry.
    plugin::LockedPlugin renamed = pin("v1.0.0", c1, test::plugin_files("toy"));
    renamed.name = "tyo";
    std::ofstream(env.root / "ulsp.lock", std::ios::binary) << plugin::render_lockfile({{renamed}});
    EXPECT_NE(error_of<core::PluginError>([&] {
                  restore_plugins(env);
              }).find("[plugin.tyo] holds a plugin named 'toy'"),
              std::string::npos);
}

TEST_F(EngineInstallPlugin, RestoreValidatesEveryPinBeforeItPublishesAny) {
    install_plugin(env, {git, "v1.0.0"});
    const std::string other = other_repo("zed", c2, test::plugin_files("zed"));
    install_plugin(env, {other, "HEAD"});
    fs::remove_all(env.store);
    // `toy` restores cleanly; `zed`, later in name order, now serves other bytes.
    forge.routes[other + "/archive/" + c2 + ".tar.gz"] =
        test::forge_archive(c2, test::plugin_files("zed", "(evil) @x\n"));
    EXPECT_THROW(restore_plugins(env), core::IntegrityError);
    EXPECT_EQ(stored(), 0U);

    forge.routes[other + "/archive/" + c2 + ".tar.gz"] =
        test::forge_archive(c2, test::plugin_files("zed"));
    const std::size_t loads = plugin::official_plugin_loads();
    EXPECT_EQ(restore_plugins(env), "toy 111111111111 fetched\nzed 222222222222 fetched\n");
    EXPECT_EQ(stored(), 2U);
    // The official set is loaded once for the batch, not once per pin.
    EXPECT_EQ(plugin::official_plugin_loads() - loads, 1U);
}

TEST_F(EngineInstallPlugin, UpdateValidatesEveryPinBeforeItPublishesAny) {
    forge.routes[by("main")] = forge.routes[by("v1.0.0")];
    install_plugin(env, {git, "main"});
    const std::string other = other_repo("zed", c2, test::plugin_files("zed"));
    install_plugin(env, {other, "HEAD"});
    const std::string before = lock_text();
    ASSERT_EQ(stored(), 2U);

    // `toy` moves to a valid commit; `zed` moves to an invalid plugin.
    forge.routes[by("main")] = test::forge_archive(
        std::string(40, '3'), test::plugin_files("toy", "(identifier) @next\n"));
    forge.routes[other + "/archive/HEAD.tar.gz"] =
        test::forge_archive(std::string(40, '4'), {{"plugin.lua", "return { name = \"zed\" }\n"}});
    EXPECT_THROW(update_plugins(env, ""), core::PluginError);
    EXPECT_EQ(lock_text(), before);
    EXPECT_EQ(stored(), 2U);
}

TEST_F(EngineInstallPlugin, AVersion1LockfileIsMigratedByFetchingItsCommits) {
    const std::string v1 =
        "version = 1\n\n[plugin.toy]\ngit = \"" + git + "\"\ncommit = \"" + c1 + "\"\n";
    std::ofstream(env.root / "ulsp.lock", std::ios::binary) << v1;
    EXPECT_EQ(list_plugins(env), "toy  " + c1 + "  111111111111  unmigrated  " + git + "\n");
    for (const auto& run : std::vector<std::function<void()>>{
             [&] { install_plugin(env, {git, "v1.0.0"}); }, [&] { update_plugins(env, ""); },
             [&] { remove_plugin(env, "toy"); }}) {
        const std::string error = error_of<core::ConfigError>(run);
        EXPECT_NE(error.find("ulsp.lock is version 1: plugin 'toy' has no content hash"),
                  std::string::npos)
            << error;
        EXPECT_NE(error.find("run `ulsp plugin install` with no URL once"), std::string::npos);
    }
    EXPECT_EQ(lock_text(), v1);

    forge.requests.clear();
    EXPECT_EQ(restore_plugins(env), "toy 111111111111 fetched\nulsp.lock rewritten as version 2\n");
    EXPECT_EQ(forge.requests, std::vector<std::string>{by(c1)}); // the pinned commit, exactly
    EXPECT_EQ(lock_text(), plugin::render_lockfile({{pin(c1, c1, test::plugin_files("toy"))}}));
    EXPECT_EQ(plugin::load_locked_plugins(env.root, env.store, env.options).size(), 1U);
    EXPECT_EQ(restore_plugins(env), "toy 111111111111 already installed\n");
}

TEST_F(EngineInstallPlugin, AStoreEntryReplacedByAFileIsAnErrorNotACrash) {
    install_plugin(env, {git, "v1.0.0"});
    const fs::path stored_dir =
        plugin::store_dir(env.store, pin("v1.0.0", c1, test::plugin_files("toy")));
    fs::remove_all(stored_dir);
    std::ofstream(stored_dir, std::ios::binary) << "not a directory\n";
    EXPECT_EQ(list_plugins(env),
              "toy  v1.0.0  111111111111  modified  https://forge.example/o/toy\n");
    EXPECT_NE(
        error_of<core::IntegrityError>([&] { restore_plugins(env); }).find("is not a directory"),
        std::string::npos);
    EXPECT_THROW(install_plugin(env, {git, "v1.0.0"}), core::IntegrityError);
}

} // namespace
} // namespace ulsp::install
