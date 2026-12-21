// `ulsp plugin …` end to end over real HTTP — against a loopback fixture
// server, never the internet.
#include "../core/temp_dir.hpp"
#include "../update/fixture_server.hpp"
#include "engine/core/error.hpp"
#include "engine/install/plugin_command.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "plugin_archive_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>

namespace ulsp::install {
namespace {

namespace fs = std::filesystem;

PluginCommand parse(const std::vector<std::string_view>& args) {
    return parse_plugin_command(args);
}

std::string usage_error(const std::vector<std::string_view>& args) {
    try {
        (void)parse(args);
    } catch (const core::ConfigError& e) {
        return e.problem();
    }
    ADD_FAILURE() << "parsed without error";
    return {};
}

TEST(EngineInstallPluginCommand, ParsesEachVerb) {
    using Verb = PluginCommand::Verb;
    EXPECT_EQ(parse({"plugin"}).verb, Verb::help);
    EXPECT_EQ(parse({"plugin", "install", "--help"}).verb, Verb::help);
    PluginCommand command = parse({"plugin", "install", "https://h/o/r@v1"});
    EXPECT_EQ(command.verb, Verb::install);
    EXPECT_EQ(command.argument, "https://h/o/r@v1");
    EXPECT_FALSE(command.root.has_value());
    command = parse({"plugin", "--root", "/w", "install"});
    EXPECT_EQ(command.verb, Verb::install);
    EXPECT_TRUE(command.argument.empty());
    EXPECT_EQ(command.root, fs::path("/w"));
    EXPECT_EQ(parse({"plugin", "update"}).verb, Verb::update);
    EXPECT_EQ(parse({"plugin", "update", "toy"}).argument, "toy");
    EXPECT_EQ(parse({"plugin", "remove", "toy"}).verb, Verb::remove);
    EXPECT_EQ(parse({"plugin", "list"}).verb, Verb::list);
    EXPECT_EQ(parse({"plugin", "check", "dir"}).verb, Verb::check);
}

TEST(EngineInstallPluginCommand, BadUsageNamesTheWord) {
    EXPECT_EQ(usage_error({"plugin", "add", "x"}), "unknown plugin command 'add'");
    EXPECT_EQ(usage_error({"plugin", "remove"}), "`plugin remove` needs an argument");
    EXPECT_EQ(usage_error({"plugin", "check"}), "`plugin check` needs an argument");
    EXPECT_EQ(usage_error({"plugin", "list", "x"}), "`plugin list` takes no argument, got 'x'");
    EXPECT_EQ(usage_error({"plugin", "install", "a", "b"}), "unexpected argument 'b'");
    EXPECT_EQ(usage_error({"plugin", "list", "--force"}), "unknown option '--force'");
    EXPECT_EQ(usage_error({"plugin", "list", "--root"}), "--root needs a directory");
}

TEST(EngineInstallPluginCommand, IsOnlyThePluginCommand) {
    EXPECT_FALSE(run_plugin_command(std::vector<std::string_view>{}).has_value());
    EXPECT_FALSE(run_plugin_command(std::vector<std::string_view>{"install"}).has_value());
    EXPECT_EQ(run_plugin_command(std::vector<std::string_view>{"plugin", "--help"}), 0);
    EXPECT_EQ(run_plugin_command(std::vector<std::string_view>{"plugin", "bogus"}), 2);
}

TEST(EngineInstallPluginCommand, CheckValidatesADirectoryTheWayTheDaemonLoadsIt) {
    const PluginEnv env{{}, {}, {}, test::options()};
    EXPECT_EQ(run_plugin(parse({"plugin", "check", ULSP_PLUGIN_FIXTURES "/toy-lang"}), env),
              "ok: toy-lang 1.2.3\n  languages: toy\n  queries: tags highlights facts\n"
              "  callbacks: 1\n");
    EXPECT_THROW(
        (void)run_plugin(parse({"plugin", "check", ULSP_PLUGIN_FIXTURES "/toy-lang/queries"}), env),
        core::PluginError);
}

TEST(EngineInstallPluginCommand, InstallsListsAndRestoresOverHttp) {
    const test::TempDir dir;
    test::FixtureServer forge;
    const std::string commit(40, 'c');
    const test::Files files{
        {"plugin.lua", test::with_callback("toy", "return 'vendor/' .. spec .. '.toy'")}};
    const std::string archive = test::forge_archive(commit, files);
    // The tag redirects the way a forge's download host does; the commit is served chunked.
    forge.set("/o/toy/archive/v1.0.0.tar.gz", {302, "", {{"Location", "/dl/toy-v1"}}, {}, {}});
    forge.set("/dl/toy-v1", {200, archive, {}, {}, {}});
    forge.set("/o/toy/archive/" + commit + ".tar.gz", {200, archive, {}, 512, {}});

    fs::create_directories(dir.path() / "project");
    const PluginEnv env{dir.path() / "project", dir.path() / "store", http_fetch(),
                        test::options()};
    const std::string git = forge.url("/o/toy");

    const std::string installed =
        run_plugin(parse({"plugin", "install", std::string_view(git + "@v1.0.0")}), env);
    EXPECT_EQ(installed, "installed toy 0.1.0 from " + git + " at v1.0.0 (cccccccccccc, new)\n");
    const plugin::LockedPlugin pin = plugin::load_lockfile(env.root)->plugins.at(0);
    EXPECT_EQ(pin.commit, commit);
    EXPECT_EQ(pin.content, test::content_of(files));
    EXPECT_EQ(run_plugin(parse({"plugin", "list"}), env),
              "toy  v1.0.0  cccccccccccc  installed  " + git + "\n");

    fs::remove_all(env.store);
    EXPECT_EQ(run_plugin(parse({"plugin", "install"}), env), "toy cccccccccccc fetched\n");
    EXPECT_EQ(forge.hits("/o/toy/archive/" + commit + ".tar.gz"), 1);

    // What a serving process does with the pin: load it from the store beside
    // the official plugins, route its files to it and run its callback.
    std::vector<plugin::Plugin> all = plugin::load_official_plugins(env.options);
    for (plugin::Plugin& locked : plugin::load_locked_plugins(env.root, env.store, env.options)) {
        all.push_back(std::move(locked));
    }
    const plugin::Registry registry(std::move(all));
    const auto match = registry.for_path("src/main.toy");
    ASSERT_TRUE(match.has_value());
    EXPECT_EQ(match->plugin->manifest.name, "toy");
    const std::vector<plugin::Value> args{std::string("std"), std::string("src/main.toy")};
    const auto answer = registry.call(*match->plugin, test::first_callback(*match->plugin), args);
    ASSERT_TRUE(answer.has_value()) << answer.error().what();
    EXPECT_EQ(std::get<std::string>(answer.value()), "vendor/std.toy");
    EXPECT_EQ(registry.for_path("src/main.lua")->plugin->manifest.name, "lua");

    EXPECT_EQ(run_plugin(parse({"plugin", "remove", "toy"}), env), "removed toy from ulsp.lock\n");
}

TEST(EngineInstallPluginCommand, AMissingRefIsTheForges404) {
    const test::TempDir dir;
    const test::FixtureServer forge;
    const PluginEnv env{dir.path(), dir.path() / "store", http_fetch(), test::options()};
    const std::string argument = forge.url("/o/toy") + "@v9";
    try {
        (void)run_plugin(parse({"plugin", "install", std::string_view(argument)}), env);
        FAIL() << "installed a 404";
    } catch (const core::IoError& e) {
        EXPECT_EQ(e.problem(),
                  "cannot fetch " + forge.url("/o/toy/archive/v9.tar.gz") + ": HTTP 404");
    }
    EXPECT_FALSE(fs::exists(dir.path() / "ulsp.lock"));
}

} // namespace
} // namespace ulsp::install
