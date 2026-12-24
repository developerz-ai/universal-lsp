// `ulsp plugin` under contention and in batches: the lease, the all-or-nothing
// order, version 1 migration, and a store someone else edited.
#include "engine/plugin/official.hpp"
#include "install/config_lease.hpp"
#include "plugin_install_fixture.hpp"

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace ulsp::install {
namespace {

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
        {{"plugin.lua", "return { name = \"other\", version = \"0.1.0\", engine = \">=1.0\",\n"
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
    EXPECT_EQ(plugin::official_plugin_loads() - loads, plugin::official_plugins().size());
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

// The lease guards the lockfile, so it lives beside it: two commands on one
// checkout contend even when each runs with its own cache directory.
TEST_F(EngineInstallPlugin, TheLeaseIsBesideTheLockfileWhateverTheStore) {
    install_plugin(env, {git, "v1.0.0"});
    PluginEnv other_cache = env;
    other_cache.store = dir.path() / "another-cache" / "plugins";
    EXPECT_EQ(plugin_lease_path(other_cache), plugin_lease_path(env));
    EXPECT_EQ(plugin_lease_path(env), env.root / ".ulsp" / "plugin.lease");
    std::ifstream ignore(env.root / ".ulsp" / ".gitignore", std::ios::binary);
    std::stringstream ignored;
    ignored << ignore.rdbuf();
    EXPECT_EQ(ignored.str(), "*\n"); // never committed
    const std::string before = lock_text();
    {
        const ConfigLease held(plugin_lease_path(env), ConfigLease::Mode::client);
        ASSERT_TRUE(held.valid());
        EXPECT_NE(error_of<core::ConfigError>([&] {
                      remove_plugin(other_cache, "toy");
                  }).find("another `ulsp plugin` command is changing"),
                  std::string::npos);
    }
    EXPECT_EQ(lock_text(), before);
}

// Looked up by repository, not by the name the fetched manifest claims.
TEST_F(EngineInstallPlugin, ARepositoryIsOnePinWhateverItsManifestNowSays) {
    install_plugin(env, {git, "v1.0.0"});
    const std::string before = lock_text();
    // The pinned commit, now serving a manifest renamed to claim another language.
    forge.routes[by("v1.0.0")] = test::forge_archive(c1, test::plugin_files("toy2"));
    const std::string same_commit =
        error_of<core::IntegrityError>([&] { install_plugin(env, {git, "v1.0.0"}); });
    EXPECT_NE(same_commit.find("toy: https://forge.example/o/toy at " + c1 + " has content"),
              std::string::npos)
        << same_commit;
    // A new commit under a new name is a rename, never a second pin.
    forge.routes[by("v2.0.0")] = test::forge_archive(c2, test::plugin_files("toy2"));
    EXPECT_NE(error_of<core::PluginError>([&] {
                  install_plugin(env, {git, "v2.0.0"});
              }).find("the plugin is now named 'toy2', ulsp.lock pins this repository as 'toy'"),
              std::string::npos);
    EXPECT_EQ(lock_text(), before);
    EXPECT_EQ(stored(), 1U);
}

TEST_F(EngineInstallPlugin, AnEditedDestinationRefusesTheBatchBeforeAnyTreeMoves) {
    forge.routes[by("main")] = forge.routes[by("v1.0.0")];
    install_plugin(env, {git, "main"});
    const std::string other = other_repo("zed", c2, test::plugin_files("zed"));
    install_plugin(env, {other, "HEAD"});
    const std::string before = lock_text();

    // Both refs move to valid plugins. `zed`, later in name order, lands on a
    // store directory that already exists under its hash with other bytes.
    const test::Files next_toy = test::plugin_files("toy", "(identifier) @next\n");
    const test::Files next_zed = test::plugin_files("zed", "(identifier) @next\n");
    forge.routes[by("main")] = test::forge_archive(std::string(40, '3'), next_toy);
    forge.routes[other + "/archive/HEAD.tar.gz"] =
        test::forge_archive(std::string(40, '4'), next_zed);
    const fs::path taken = env.store / test::content_of(next_zed).substr(7);
    fs::create_directories(taken);
    std::ofstream(taken / "plugin.lua", std::ios::binary) << "return {}\n";

    EXPECT_NE(error_of<core::IntegrityError>([&] {
                  update_plugins(env, "");
              }).find("it was edited after install"),
              std::string::npos);
    EXPECT_FALSE(fs::exists(env.store / test::content_of(next_toy).substr(7)));
    EXPECT_EQ(lock_text(), before);
}

// The lease directory is the checkout's own, or nothing is written.
TEST_F(EngineInstallPlugin, ALeaseDirectoryThatIsNotARealDirectoryIsRefused) {
    const fs::path ulsp = env.root / ".ulsp";
    std::ofstream(ulsp, std::ios::binary) << "a file\n";
    forge.requests.clear();
    const std::string as_file =
        error_of<core::ConfigError>([&] { install_plugin(env, {git, "v1.0.0"}); });
    EXPECT_NE(as_file.find(ulsp.generic_string() +
                           " is a link or a file, not a directory of this project"),
              std::string::npos)
        << as_file;
    EXPECT_TRUE(forge.requests.empty());
    EXPECT_FALSE(fs::exists(env.root / "ulsp.lock"));
    fs::remove(ulsp);

#if !defined(_WIN32)
    // A link to somewhere else: that directory gets no lease and no
    // `.gitignore` hiding its files.
    const fs::path elsewhere = dir.path() / "elsewhere";
    fs::create_directories(elsewhere);
    std::ofstream(elsewhere / "notes.txt", std::ios::binary) << "untracked\n";
    fs::create_directory_symlink(elsewhere, ulsp);
    for (const auto& run : std::vector<std::function<void()>>{
             [&] { install_plugin(env, {git, "v1.0.0"}); }, [&] { restore_plugins(env); },
             [&] { update_plugins(env, ""); }, [&] { remove_plugin(env, "toy"); }}) {
        EXPECT_NE(error_of<core::ConfigError>(run).find("is a link or a file, not a directory"),
                  std::string::npos);
    }
    EXPECT_FALSE(fs::exists(elsewhere / ".gitignore"));
    EXPECT_FALSE(fs::exists(elsewhere / "plugin.lease"));
    EXPECT_TRUE(forge.requests.empty());
    fs::remove(ulsp);

    // A `.gitignore` that is itself a link is left alone, not written through.
    fs::create_directory(ulsp);
    fs::create_symlink(elsewhere / "target", ulsp / ".gitignore");
    install_plugin(env, {git, "v1.0.0"});
    EXPECT_FALSE(fs::exists(elsewhere / "target"));
#endif
}

/// A plugin of ulsp 0.x: its `engine`, and a key that 1.0 has not.
test::Files made_for_0x(const std::string& name) {
    test::Files files = test::plugin_files(name);
    std::string& lua = files.at(0).second;
    lua.replace(lua.find(">=1.0"), 5, ">=0.5");
    lua.insert(lua.rfind('}'), "  scopes = { \"block\" },\n");
    return files;
}

std::string refused_line(const std::string& name, const std::string& source) {
    return "warning: plugin '" + name + "' (" + source + "): key 'engine' asks for >=0.5, ";
}

// A project with two plugins pinned in 0.x, on a machine new to it: neither pin may keep
// the other from being stored, moved or updated, or the project never reaches 1.0.
TEST_F(EngineInstallPlugin, PinsOfAnotherMajorMoveOneAtATime) {
    const test::Files old_toy = made_for_0x("toy");
    const test::Files old_zed = made_for_0x("zed");
    forge.routes[by("v0.1.0")] = test::forge_archive(c1, old_toy);
    forge.routes[by(c1)] = forge.routes[by("v0.1.0")];
    const std::string other = other_repo("zed", c2, old_zed);
    const std::string toy_refused = refused_line("toy", git + "@111111111111");
    const std::string zed_refused = refused_line("zed", other + "@222222222222");
    const plugin::LockedPlugin zed{"zed", other, "HEAD", c2, test::content_of(old_zed)};
    std::ofstream(env.root / "ulsp.lock", std::ios::binary)
        << plugin::render_lockfile({{pin("v0.1.0", c1, old_toy), zed}});

    const std::string restored = restore_plugins(env);
    EXPECT_TRUE(
        restored.starts_with("toy 111111111111 fetched\nzed 222222222222 fetched\n" + toy_refused))
        << restored;
    EXPECT_NE(restored.find(zed_refused), std::string::npos) << restored;
    EXPECT_NE(restored.find("`ulsp plugin install " + other + "@<ref>` moves it"),
              std::string::npos)
        << restored;
    EXPECT_EQ(stored(), 2U);
    EXPECT_EQ(list_plugins(env), "toy  v0.1.0  111111111111  refused  " + git +
                                     "\nzed  HEAD  222222222222  refused  " + other + "\n");
    const std::string same = update_plugins(env, "");
    EXPECT_NE(same.find("zed is up to date at HEAD"), std::string::npos) << same;
    EXPECT_NE(same.find(toy_refused), std::string::npos) << same;
    EXPECT_NE(same.find(zed_refused), std::string::npos) << same;

    // `toy` has a version for this major: only `zed` is still warned about.
    forge.routes[by("v1.0.0")] =
        test::forge_archive(std::string(40, '3'), test::plugin_files("toy"));
    const std::string moved = install_plugin(env, {git, "v1.0.0"});
    EXPECT_TRUE(moved.starts_with("installed toy 0.1.0 from " + git + " at v1.0.0")) << moved;
    EXPECT_EQ(moved.find(toy_refused), std::string::npos) << moved;
    EXPECT_NE(moved.find(zed_refused), std::string::npos) << moved;
    // What serves the project still refuses, and names the pin, not a directory of the store.
    const std::string served = error_of<plugin::EngineRefused>(
        [&] { static_cast<void>(plugin::load_locked_plugins(env.root, env.store, env.options)); });
    EXPECT_NE(served.find("plugin 'zed' (" + other + "@222222222222): key 'engine' asks for"),
              std::string::npos)
        << served;
    EXPECT_EQ(served.find(env.store.generic_string()), std::string::npos) << served;

    forge.routes[other + "/archive/HEAD.tar.gz"] =
        test::forge_archive(std::string(40, '4'), test::plugin_files("zed"));
    EXPECT_EQ(update_plugins(env, ""),
              "toy is up to date at v1.0.0 (333333333333)\n"
              "updated zed to 0.1.0 at HEAD (222222222222 -> 444444444444)\n");
    EXPECT_EQ(plugin::load_locked_plugins(env.root, env.store, env.options).size(), 2U);
}

// Only a pin that is there already is forgiven: nothing new comes in that would not load.
TEST_F(EngineInstallPlugin, APluginOfAnotherMajorIsNeverInstalledNorUpdatedTo) {
    forge.routes[by("v0.1.0")] = test::forge_archive(c2, made_for_0x("toy"));
    const std::string error =
        error_of<plugin::EngineRefused>([&] { install_plugin(env, {git, "v0.1.0"}); });
    EXPECT_NE(error.find(git + "@222222222222/plugin.lua: key 'engine' asks for >=0.5"),
              std::string::npos)
        << error;
    EXPECT_EQ(stored(), 0U);
    EXPECT_FALSE(fs::exists(env.root / "ulsp.lock"));

    forge.routes[by("main")] = forge.routes[by("v1.0.0")];
    install_plugin(env, {git, "main"});
    const std::string before = lock_text();
    forge.routes[by("main")] = forge.routes[by("v0.1.0")];
    EXPECT_THROW(update_plugins(env, ""), plugin::EngineRefused);
    EXPECT_EQ(lock_text(), before);
}

} // namespace
} // namespace ulsp::install
