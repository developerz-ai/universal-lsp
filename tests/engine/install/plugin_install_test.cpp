#include "plugin_install_fixture.hpp"

namespace ulsp::install {
namespace {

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

    // A query its grammar has no node for: the plugin's fault too, and named alike.
    forge.routes[by("query")] = test::forge_archive(
        c2, {{"plugin.lua",
              test::manifest("toy", "  queries = { tags = '(no_such_node) @name' },\n")}});
    const std::string query =
        error_of<core::PluginError>([&] { install_plugin(env, {git, "query"}); });
    EXPECT_NE(query.find("https://forge.example/o/toy@222222222222"), std::string::npos) << query;
    EXPECT_EQ(query.find(".stage-"), std::string::npos) << query;

    // Claims `.lua`, which the official lua plugin serves.
    forge.routes[by("clash")] = test::forge_archive(
        c2, {{"plugin.lua", "return { name = \"toy\", version = \"0.1.0\", engine = \">=1.0\",\n"
                            "  languages = { { id = \"toy\", extensions = { \".lua\" } } },\n"
                            "  grammar = { official = \"lua\" } }\n"}});
    const std::string clash =
        error_of<core::PluginError>([&] { install_plugin(env, {git, "clash"}); });
    EXPECT_NE(clash.find(".lua"), std::string::npos) << clash;
    EXPECT_NE(clash.find("plugins/lua"), std::string::npos) << clash;

    // Claims the `python3` interpreter: refused as `ulsp serve` would refuse it.
    forge.routes[by("shebang")] = test::forge_archive(
        c2, {{"plugin.lua", "return { name = \"toy\", version = \"0.1.0\", engine = \">=1.0\",\n"
                            "  languages = { { id = \"toy\", extensions = { \".toy\" },\n"
                            "                  shebangs = { \"python3\" } } },\n"
                            "  grammar = { official = \"lua\" } }\n"}});
    const std::string shebang =
        error_of<core::ConfigError>([&] { install_plugin(env, {git, "shebang"}); });
    EXPECT_NE(shebang.find("python3"), std::string::npos) << shebang;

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
        c2, {{"plugin.lua", "return { name = \"other\", version = \"0.1.0\", engine = \">=1.0\",\n"
                            "  languages = { { id = \"other\", extensions = { \".toy\" } } },\n"
                            "  grammar = { official = \"lua\" } }\n"}});
    EXPECT_NE(
        error_of<core::PluginError>([&] { install_plugin(env, {other, "HEAD"}); }).find(".toy"),
        std::string::npos);
    EXPECT_EQ(plugin::load_lockfile(env.root)->plugins.size(), 1U);
}

TEST_F(EngineInstallPlugin, ATruncatedArchiveIsNeverPinned) {
    const std::string tar = test::forge_tar(c2, test::plugin_files("toy"));
    // Cut after the complete plugin.lua entry: what is left is a valid plugin.
    const std::size_t second = tar.find("toy-1.0.0/queries/tags.scm");
    ASSERT_NE(second, std::string::npos);
    forge.routes[by("cut")] = test::gzip_stored(tar.substr(0, second));
    EXPECT_NE(error_of<core::IntegrityError>([&] {
                  install_plugin(env, {git, "cut"});
              }).find("it ends without the end-of-archive marker"),
              std::string::npos);
    EXPECT_FALSE(fs::exists(env.root / "ulsp.lock"));
    EXPECT_EQ(stored(), 0U);
}

// `.git`, a trailing slash and the host's case spell one repository.
TEST_F(EngineInstallPlugin, TheSameRepositorySpelledAnotherWayIsTheSamePin) {
    install_plugin(env, {git + ".git", "v1.0.0"});
    for (const std::string& spelling :
         {git, git + "/", std::string("https://FORGE.example/o/toy.git")}) {
        EXPECT_NE(install_plugin(env, {spelling, "v1.0.0"}).find("unchanged"), std::string::npos)
            << spelling;
        const plugin::Lockfile lock = plugin::load_lockfile(env.root).value_or(plugin::Lockfile{});
        ASSERT_EQ(lock.plugins.size(), 1U);
        EXPECT_EQ(lock.plugins[0].git, spelling); // the latest spelling is the one kept
    }
    // The pinned-commit check sees through the spelling too.
    forge.routes[by("v1.0.0")] = test::forge_archive(c1, test::plugin_files("toy", "(evil) @x\n"));
    EXPECT_THROW(install_plugin(env, {git + "/", "v1.0.0"}), core::IntegrityError);
    // Another path is another repository, and the name is taken.
    forge.routes["https://forge.example/o/Toy/archive/HEAD.tar.gz"] =
        test::forge_archive(c2, test::plugin_files("toy"));
    EXPECT_THROW(install_plugin(env, {"https://forge.example/o/Toy", "HEAD"}), core::ConfigError);
}

} // namespace
} // namespace ulsp::install
