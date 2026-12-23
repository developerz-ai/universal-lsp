// `ulsp plugin …` end to end over real HTTP — against a loopback fixture
// server, never the internet.
#include "../cli/command_output.hpp"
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
#include <fstream>
#include <optional>

namespace ulsp::install {
namespace {

namespace fs = std::filesystem;

test::Ran run(const std::vector<std::string_view>& args, const PluginEnv& env) {
    const auto parsed = test::parse_line(args);
    return test::run_handler([&](auto& out) { return run_plugin(parsed, env, out); });
}

std::string usage_error(const std::vector<std::string_view>& args) {
    try {
        static_cast<void>(test::parse_line(args));
    } catch (const cli::UsageError& e) {
        return e.problem();
    }
    ADD_FAILURE() << "parsed without error";
    return {};
}

TEST(EngineInstallPluginCommand, BadUsageNamesTheWord) {
    EXPECT_EQ(usage_error({"plugin", "add", "x"}), "'add' is not a plugin command");
    EXPECT_EQ(usage_error({"plugin", "remove"}), "`plugin remove` needs <name>");
    EXPECT_EQ(usage_error({"plugin", "check"}), "`plugin check` needs <dir>");
    EXPECT_EQ(usage_error({"plugin", "list", "x"}), "unexpected 'x'");
    EXPECT_EQ(usage_error({"plugin", "install", "a", "b"}), "unexpected 'b'");
    EXPECT_EQ(usage_error({"plugin", "list", "--force"}), "`plugin list` has no option '--force'");
    EXPECT_EQ(usage_error({"plugin", "list", "--root"}), "--root needs a value");
}

TEST(EngineInstallPluginCommand, CheckValidatesADirectoryTheWayTheDaemonLoadsIt) {
    const PluginEnv env{{}, {}, {}, test::options()};
    const auto ok = run({"plugin", "check", ULSP_PLUGIN_FIXTURES "/toy-lang"}, env);
    EXPECT_EQ(ok.text, "ok: toy-lang 1.2.3, toy language for the plugin system tests\n"
                       "  languages: toy\n  queries: tags highlights facts\n  callbacks: 1\n");
    EXPECT_EQ(ok.data, R"({"name":"toy-lang","version":"1.2.3",)"
                       R"("description":"toy language for the plugin system tests",)"
                       R"("languages":["toy"],"queries":["tags","highlights","facts"],)"
                       R"("callbacks":1,"provisional":[]})");
    // What may change in a minor release is named, so its author knows what to check again.
    const test::TempDir dir;
    dir.write("plugin.lua", test::manifest("toy", "  receivers = { constructions = {} },\n"));
    const std::string path = dir.path().string();
    const auto toy = run({"plugin", "check", path}, env);
    EXPECT_NE(toy.text.find("  provisional: receivers\n  note: a minor release of ulsp may change"),
              std::string::npos)
        << toy.text;
    EXPECT_NE(toy.data.find(R"("provisional":["receivers"])"), std::string::npos) << toy.data;
}

// "Invalid" is what a gate in CI asks for: exit 1, and not the exit 4 of a ulsp that broke.
TEST(EngineInstallPluginCommand, CheckAnswersThatAPluginIsInvalid) {
    const PluginEnv env{{}, {}, {}, test::options({.load_instructions = 100'000})};
    const test::TempDir dir;
    const std::string path = dir.path().string();
    const auto none = run({"plugin", "check", path}, env);
    EXPECT_EQ(none.exit, cli::Exit::verdict_false);
    EXPECT_EQ(none.summary, "invalid: " + dir.path().generic_string() +
                                ": there is no plugin.lua in this plugin dir (fix: a plugin dir "
                                "holds plugin.lua at its root (docs/plugins/authoring.md))");
    EXPECT_EQ(none.data, "{}");
    dir.write("plugin.lua", test::manifest("toy", "  langauges = {},\n"));
    const auto unknown = run({"plugin", "check", path}, env);
    EXPECT_EQ(unknown.exit, cli::Exit::verdict_false);
    EXPECT_NE(unknown.summary.find("key 'langauges' is not a known key"), std::string::npos);
    dir.write("plugin.lua", "while true do end\n");
    EXPECT_EQ(run({"plugin", "check", path}, env).exit, cli::Exit::verdict_false);
    // A path that is no directory is the caller's mistake, not the plugin's.
    const std::string gone = path + "/gone";
    EXPECT_THROW(static_cast<void>(run({"plugin", "check", gone}, env)), cli::UsageError);
}

/// How the command line ends when `args` fail with a VerbFailure.
std::optional<cli::Exit> failure(const std::vector<std::string_view>& args, const PluginEnv& env) {
    try {
        static_cast<void>(run(args, env));
    } catch (const cli::VerbFailure& e) {
        return e.exit();
    }
    return std::nullopt;
}

// Exit 3, which every other command gives for it: 2 would send its caller looking for a
// mistake in the command.
TEST(EngineInstallPluginCommand, AProjectThatIsNotReadyIsNoMistakeOfTheCaller) {
    const test::TempDir dir;
    const PluginEnv env{dir.path(), dir.path() / "store", {}, test::options()};
    constexpr auto unusable = cli::Exit::unusable;
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"plugin", "install"}, {"plugin", "update"}}) {
        EXPECT_EQ(failure(args, env), unusable) << args[1] << " without a lockfile";
    }
    EXPECT_EQ(run({"plugin", "list"}, env).exit, cli::Exit::ok);
    const std::string head = "version = 2\n\n[plugin.toy]\n";
    for (const std::string& text : {std::string("garbage\n"), head}) {
        dir.write("ulsp.lock", text);
        for (const std::vector<std::string_view>& args :
             {std::vector<std::string_view>{"plugin", "list"},
              {"plugin", "install"},
              {"plugin", "install", "https://example.com/o/toy"},
              {"plugin", "update"},
              {"plugin", "remove", "toy"}}) {
            EXPECT_EQ(failure(args, env), unusable) << args[1] << text;
        }
    }
    // A name it does not pin is one the caller gave.
    dir.write("ulsp.lock", "version = 2\n");
    EXPECT_THROW(static_cast<void>(run({"plugin", "remove", "toy"}, env)), core::ConfigError);
}

// Such a plugin loads, and would fail at the first file of its language.
TEST(EngineInstallPluginCommand, CheckCompilesTheQueriesAndNamesAnUnknownKind) {
    const test::TempDir dir;
    const PluginEnv env{{}, {}, {}, test::options()};
    const auto check = [&](const std::string& tags, cli::Exit exit) {
        std::ofstream(dir.path() / "plugin.lua", std::ios::trunc)
            << test::manifest("toy", "  queries = { tags = [[" + tags + "]] },\n");
        const auto path = dir.path().string();
        const auto checked = run({"plugin", "check", path}, env);
        EXPECT_EQ(checked.exit, exit) << checked.summary;
        return checked.summary;
    };
    constexpr auto invalid = cli::Exit::verdict_false;
    const auto good = check("(function_declaration name: (identifier) @name) @definition.function",
                            cli::Exit::ok);
    EXPECT_TRUE(good.starts_with("ok: toy")) << good;
    const auto kind =
        check("(function_declaration name: (identifier) @name) @definition.trait", invalid);
    EXPECT_NE(kind.find("unknown kind @definition.trait"), std::string::npos) << kind;
    EXPECT_NE(kind.find("struct, interface, enum"), std::string::npos) << kind;
    const auto node = check("(trait_item name: (identifier) @name) @definition.interface", invalid);
    EXPECT_NE(node.find("toy"), std::string::npos) << node;
    EXPECT_FALSE(node.starts_with("ok")) << node;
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

    const std::string at_tag = git + "@v1.0.0";
    const auto installed = run({"plugin", "install", at_tag}, env);
    EXPECT_NE(installed.data.find(R"("name":"toy","git":")" + git + R"(","ref":"v1.0.0")"),
              std::string::npos)
        << installed.data;
    EXPECT_EQ(installed.text,
              "installed toy 0.1.0 from " + git + " at v1.0.0 (cccccccccccc, new)\n");
    const plugin::LockedPlugin pin = plugin::load_lockfile(env.root)->plugins.at(0);
    EXPECT_EQ(pin.commit, commit);
    EXPECT_EQ(pin.content, test::content_of(files));
    EXPECT_EQ(run({"plugin", "list"}, env).text,
              "toy  v1.0.0  cccccccccccc  installed  " + git + "\n");

    fs::remove_all(env.store);
    EXPECT_EQ(run({"plugin", "install"}, env).text, "toy cccccccccccc fetched\n");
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

    const auto removed = run({"plugin", "remove", "toy"}, env);
    EXPECT_EQ(removed.text, "removed toy from ulsp.lock\n");
    EXPECT_NE(removed.data.find(R"("plugins":[])"), std::string::npos) << removed.data;
}

TEST(EngineInstallPluginCommand, AMissingRefIsTheForges404) {
    const test::TempDir dir;
    const test::FixtureServer forge;
    const PluginEnv env{dir.path(), dir.path() / "store", http_fetch(), test::options()};
    const std::string argument = forge.url("/o/toy") + "@v9";
    try {
        static_cast<void>(run({"plugin", "install", argument}, env));
        FAIL() << "installed a 404";
    } catch (const core::IoError& e) {
        EXPECT_EQ(e.problem(),
                  "cannot fetch " + forge.url("/o/toy/archive/v9.tar.gz") + ": HTTP 404");
    }
    EXPECT_FALSE(fs::exists(dir.path() / "ulsp.lock"));
}

} // namespace
} // namespace ulsp::install
