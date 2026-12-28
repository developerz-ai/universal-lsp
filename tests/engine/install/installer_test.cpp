// `ulsp install --client` / `uninstall` against a throwaway home directory:
// the round trip leaves every file byte-identical (slice 21's contract).
#include "engine/install/command.hpp"
#include "installer_fixture.hpp"

namespace {

using namespace ulsp::test::install_fixture;

class InstallTest : public InstallFixture {};

INSTANTIATE_TEST_SUITE_P(Umask, InstallTest, ulsp::test::umasks());

TEST_P(InstallTest, RoundTripIntoAnEmptyHomeLeavesNothingBehind) {
    for (const std::string_view client : ulsp::install::client_names()) {
        const auto before = snapshot(env_.home);
        install(client);
        EXPECT_NE(snapshot(env_.home), before) << client;
        uninstall(client);
        EXPECT_EQ(snapshot(env_.home), before) << client;
        EXPECT_FALSE(fs::exists(records_ / client)) << client;
    }
}

TEST_P(InstallTest, RoundTripOverExistingConfigIsByteIdentical) {
    spit(env_.home / ".claude.json", "{\n  \"numStartups\": 3,\n  \"mcpServers\": {\n    "
                                     "\"other\": {\"command\": \"x\"}\n  }\n}\n");
    spit(env_.home / ".claude" / "CLAUDE.md", "# Mine\n\nKeep this.");
    spit(env_.codex_home / "config.toml",
         "model = \"o4\"\n\n[mcp_servers.other]\ncommand = \"x\"\n");
    spit(env_.codex_home / "AGENTS.md", "");
    spit(env_.home / ".cursor" / "mcp.json", "{}");
    spit(env_.config / "opencode" / "opencode.json",
         "{\r\n  \"$schema\": \"https://opencode.ai/config.json\"\r\n}\r\n");
    spit(env_.config / "zed" / "settings.json", "// Zed settings\n{\n  \"theme\": \"One Dark\", // "
                                                "trailing comment\n  \"vim_mode\": true,\n}\n");
    spit(env_.config / "Code" / "User" / "mcp.json", "{\n\t\"servers\": {}\n}");
    const auto before = snapshot(env_.home);
    for (const std::string_view client : ulsp::install::client_names()) {
        install(client);
    }
    EXPECT_NE(slurp(env_.home / ".claude.json").find("\"ulsp\""), std::string::npos);
    for (const std::string_view client : ulsp::install::client_names()) {
        uninstall(client);
    }
    EXPECT_EQ(snapshot(env_.home), before);
}

TEST_P(InstallTest, WritesTheLaunchCommandEachClientExpects) {
    for (const std::string_view client : ulsp::install::client_names()) {
        install(client);
    }
    const std::string claude = slurp(env_.home / ".claude.json");
    EXPECT_NE(claude.find("\"command\": \"/opt/ulsp/bin/ulsp\""), std::string::npos);
    EXPECT_NE(claude.find("\"args\": [\"serve\", \"--mcp\"]"), std::string::npos);
    EXPECT_NE(slurp(env_.codex_home / "config.toml").find("[mcp_servers.ulsp]\ncommand = "),
              std::string::npos);
    EXPECT_NE(slurp(env_.config / "opencode" / "opencode.json")
                  .find("\"command\": [\"/opt/ulsp/bin/ulsp\", \"serve\""),
              std::string::npos);
    EXPECT_NE(slurp(env_.config / "zed" / "settings.json").find("\"context_servers\""),
              std::string::npos);
    const std::string told = slurp(env_.home / ".claude" / "CLAUDE.md");
    EXPECT_NE(told.find("explore"), std::string::npos);
    // `impact` alone names under half of the tests that run a change, and who started the server
    // with npx or from a container has no `ulsp` in a shell.
    EXPECT_NE(told.find("`list: \"tests\"`"), std::string::npos) << told;
    EXPECT_EQ(told.find("ulsp affected"), std::string::npos) << told;
}

TEST_P(InstallTest, AFileChangedSinceInstallLosesOnlyTheUlspEntry) {
    spit(env_.home / ".claude.json", "{\n  \"numStartups\": 1\n}\n");
    install("claude");
    // Claude Code rewrites its file all the time.
    std::string changed = slurp(env_.home / ".claude.json");
    changed.replace(changed.find("\"numStartups\": 1"), 16, "\"numStartups\": 2");
    spit(env_.home / ".claude.json", changed);
    const std::string report = uninstall("claude");
    EXPECT_NE(report.find("changed since install"), std::string::npos);
    EXPECT_EQ(slurp(env_.home / ".claude.json"), "{\n  \"numStartups\": 2\n}\n");
}

TEST_P(InstallTest, DryRunPrintsTheDiffAndWritesNothing) {
    const auto before = snapshot(env_.home);
    const std::string diff = install("cursor", true);
    EXPECT_NE(diff.find("+++ " + (env_.home / ".cursor" / "mcp.json").string()), std::string::npos);
    EXPECT_NE(diff.find("+    \"ulsp\": {"), std::string::npos);
    EXPECT_NE(diff.find("dry run"), std::string::npos);
    EXPECT_EQ(snapshot(env_.home), before);
    EXPECT_FALSE(fs::exists(records_));

    install("cursor");
    const auto installed = snapshot(env_.home);
    EXPECT_NE(uninstall("cursor", true).find("-    \"ulsp\": {"), std::string::npos);
    EXPECT_EQ(snapshot(env_.home), installed);
}

TEST_P(InstallTest, InstallingTwiceIsReportedNotRepeated) {
    install("zed");
    const auto once = snapshot(env_.home);
    EXPECT_NE(install("zed").find("already installed"), std::string::npos);
    EXPECT_EQ(snapshot(env_.home), once);
}

// Up to 0.3.0 install registered one process per session. Installing again moves
// that entry to the daemon; the user's own config still comes back byte for byte.
TEST_P(InstallTest, ARunnerEntryMovesToTheDaemon) {
    spit(env_.home / ".claude.json", "{\n  \"numStartups\": 1\n}\n");
    const auto before = snapshot(env_.home);
    const LaunchCommand runner{launch_.command, {"serve", "--mcp", "--no-daemon"}};
    for (const std::string_view client : ulsp::install::client_names()) {
        SCOPED_TRACE(client);
        ASSERT_TRUE(ulsp::install::install_client(plan_client(client, env_, runner).value(),
                                                  records_, false));
        EXPECT_NE(install(client).find("updated "), std::string::npos);
        EXPECT_EQ(install(client).find("updated "), std::string::npos);
    }
    EXPECT_NE(slurp(env_.home / ".claude.json").find("\"args\": [\"serve\", \"--mcp\"]"),
              std::string::npos);
    // Last in, first out: clients share ~/.config, and who made it removes it.
    const auto clients = ulsp::install::client_names();
    for (auto client = clients.rbegin(); client != clients.rend(); ++client) {
        SCOPED_TRACE(*client);
        uninstall(*client);
    }
    EXPECT_EQ(snapshot(env_.home), before);
}

// "restored" of a file that is gone afterwards reads as if it were still there.
TEST_P(InstallTest, UninstallSaysWhatItDidWithEachFile) {
    const auto config = env_.home / ".claude.json";
    const auto words = env_.home / ".claude" / "CLAUDE.md";
    spit(config, "{\"mine\": 1}\n");
    install("claude");
    const auto report = uninstall("claude");
    EXPECT_NE(report.find("\nrestored " + config.string() + "\n"), std::string::npos) << report;
    EXPECT_NE(report.find("\nremoved " + words.string() + ": install had made it\n"),
              std::string::npos)
        << report;
    EXPECT_EQ(report.find("restored " + words.string()), std::string::npos) << report;
    EXPECT_FALSE(fs::exists(words));
}

TEST_P(InstallTest, UninstallWithoutAnInstallIsANoOp) {
    spit(env_.home / ".cursor" / "mcp.json", "{\"mcpServers\": {}}");
    const auto before = snapshot(env_.home);
    EXPECT_NE(uninstall("cursor").find("not installed"), std::string::npos);
    EXPECT_EQ(snapshot(env_.home), before);
}

TEST_P(InstallTest, AnEntryTheUserWroteIsNeverOverwritten) {
    spit(env_.home / ".cursor" / "mcp.json",
         "{\"mcpServers\": {\"ulsp\": {\"command\": \"mine\"}}}");
    const auto done = ulsp::install::install_client(plan("cursor"), records_, false);
    ASSERT_FALSE(done);
    EXPECT_NE(std::string(done.error().what()).find("already configured"), std::string::npos);
    EXPECT_FALSE(fs::exists(records_));

    spit(env_.codex_home / "config.toml", "[mcp_servers.ulsp]\ncommand = \"mine\"\n");
    const auto codex = ulsp::install::install_client(plan("codex"), records_, false);
    ASSERT_FALSE(codex);
    EXPECT_NE(std::string(codex.error().what()).find("already configured"), std::string::npos);
    EXPECT_EQ(slurp(env_.codex_home / "config.toml"), "[mcp_servers.ulsp]\ncommand = \"mine\"\n");
}

TEST_P(InstallTest, HooksRoundTripAndNeverTouchTheUsersOwnHooks) {
    spit(env_.home / ".claude" / "settings.json", "{\n  \"model\": \"opus\"\n}\n");
    const auto before = snapshot(env_.home);
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const std::string settings = slurp(env_.home / ".claude" / "settings.json");
    EXPECT_NE(settings.find("\"PreToolUse\": [{\"matcher\": \"Grep|Glob\""), std::string::npos)
        << settings;
    EXPECT_NE(settings.find("\"command\": \"/opt/ulsp/bin/ulsp hook pre-tool-use\""),
              std::string::npos)
        << settings;
    EXPECT_NE(settings.find("\"model\": \"opus\""), std::string::npos);
    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(snapshot(env_.home), before);

    // Changed since install: only the hook goes; a hook list the user edited stays.
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    std::string edited = slurp(env_.home / ".claude" / "settings.json");
    edited.replace(edited.find("\"opus\""), 6, "\"sonnet\"");
    spit(env_.home / ".claude" / "settings.json", edited);
    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json"), "{\n  \"model\": \"sonnet\"\n}\n");

    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    edited = slurp(env_.home / ".claude" / "settings.json");
    edited.replace(edited.find("\"timeout\": 2"), 12, "\"timeout\": 9");
    spit(env_.home / ".claude" / "settings.json", edited);
    const auto kept = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_TRUE(kept);
    EXPECT_NE(kept.value().find("hooks.PreToolUse changed since install"), std::string::npos)
        << kept.value();
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json"), edited);
}

TEST_P(InstallTest, OnlyAnInstallThatWritesTheHookSpeaksOfIt) {
    for (const bool hooks : {false, true}) {
        const auto plan = ulsp::install::plan_install("claude", env_, launch_, hooks).value();
        const auto done = ulsp::install::install_client(plan, records_, false);
        ASSERT_TRUE(done);
        EXPECT_EQ(fs::exists(env_.home / ".claude" / "settings.json"), hooks);
        EXPECT_EQ(done.value().find("hook runs from the next session") != std::string::npos, hooks)
            << done.value();
        ASSERT_TRUE(ulsp::install::uninstall_client(plan, records_, false));
    }
}

TEST_P(InstallTest, HookInstalledFromAnotherBinaryIsStillOurs) {
    spit(env_.home / ".claude" / "settings.json", "{\n  \"model\": \"opus\"\n}\n");
    ASSERT_TRUE(ulsp::install::install_client(plan_client("claude", env_, launch_, true).value(),
                                              records_, false));
    std::string edited = slurp(env_.home / ".claude" / "settings.json");
    edited.replace(edited.find("\"opus\""), 6, "\"sonnet\"");
    spit(env_.home / ".claude" / "settings.json", edited);
    // Uninstalled by a ulsp at another path: its regenerated hook differs, the
    // digest recorded at install still says the hook is ours.
    const LaunchCommand moved{"/usr/local/bin/ulsp", {"serve", "--mcp"}};
    const auto done = ulsp::install::uninstall_client(
        plan_client("claude", env_, moved, true).value(), records_, false);
    ASSERT_TRUE(done);
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json"), "{\n  \"model\": \"sonnet\"\n}\n");
}

TEST_P(InstallTest, AnEscapedHookKeyIsStillTheUsers) {
    const std::string mine = "{\"hooks\": {\"\\u0050reToolUse\": [{\"matcher\": \"Bash\"}]}}";
    spit(env_.home / ".claude" / "settings.json", mine);
    EXPECT_FALSE(ulsp::install::install_client(plan_client("claude", env_, launch_, true).value(),
                                               records_, false));
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json"), mine);
}

TEST_P(InstallTest, AnUnreadableConfigAbortsInsteadOfBeingReplaced) {
    // A directory where the file should be: it exists and cannot be read as text.
    fs::create_directories(env_.home / ".claude.json");
    const auto done = ulsp::install::install_client(plan("claude"), records_, false);
    ASSERT_FALSE(done);
    EXPECT_NE(std::string(done.error().what()).find("exists but cannot be read"), std::string::npos)
        << done.error().what();
    EXPECT_TRUE(fs::is_directory(env_.home / ".claude.json"));
}

TEST_P(InstallTest, StagingNeverTouchesAFileOfTheUsers) {
    spit(env_.home / ".claude" / "settings.json", "{}\n");
    spit(env_.home / ".claude" / "settings.json.ulsp-new", "mine");
    ASSERT_TRUE(ulsp::install::install_client(plan_client("claude", env_, launch_, true).value(),
                                              records_, false));
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json.ulsp-new"), "mine");
    const auto entries =
        std::distance(fs::directory_iterator(env_.home / ".claude"), fs::directory_iterator{});
    std::string names;
    for (const auto& e : fs::directory_iterator(env_.home / ".claude")) {
        names += e.path().filename().string() + " ";
    }
    EXPECT_EQ(entries, 3) << "settings.json, CLAUDE.md and the user's file, no staging left: "
                          << names;
}

TEST_P(InstallTest, ASymlinkedConfigIsRefused) {
    spit(env_.home / "real-settings.json", "{}\n");
    fs::create_directories(env_.home / ".claude");
    std::error_code ec;
    fs::create_symlink(env_.home / "real-settings.json", env_.home / ".claude" / "settings.json",
                       ec);
    if (ec) {
        GTEST_SKIP() << ec.message();
    }
    const auto done = ulsp::install::install_client(
        plan_client("claude", env_, launch_, true).value(), records_, false);
    ASSERT_FALSE(done);
    EXPECT_NE(std::string(done.error().what()).find("symbolic link"), std::string::npos)
        << done.error().what();
    EXPECT_TRUE(fs::is_symlink(env_.home / ".claude" / "settings.json"));
    EXPECT_EQ(slurp(env_.home / "real-settings.json"), "{}\n");
}

TEST_P(InstallTest, UnappliedRecordDoesNotClaimAUsersEntry) {
    const auto file = env_.home / ".claude.json";
    const std::string mine = R"({"mcpServers":{"ulsp":{"command":"my-own-tool"}}})";
    spit(file, mine);
    spit(records_ / "claude" / "record.json",
         "{\"files\":[{\"path\":" + ulsp::install::json_quote(file.string()) +
             ",\"existed\":true,\"applied\":false,\"installed_sha256\":\"never-published\"}]}");
    const auto preview = ulsp::install::uninstall_client(plan("claude"), records_, true);
    ASSERT_TRUE(preview);
    EXPECT_EQ(preview.value(), "dry run: nothing written\n");
    EXPECT_EQ(slurp(file), mine);
}

TEST_P(InstallTest, WithoutARecordUninstallSkipsASymlinkedHookConfig) {
    const auto file = env_.home / "settings.json";
    const auto hook = env_.home / ".claude" / "settings.json";
    spit(file, "{}\n");
    fs::create_directories(hook.parent_path());
    std::error_code ec;
    fs::create_symlink(file, hook, ec);
    if (ec) {
        GTEST_SKIP() << ec.message();
    }
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto done = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_TRUE(done) << done.error().what();
    EXPECT_TRUE(fs::is_symlink(hook));
    EXPECT_EQ(slurp(file), "{}\n");
}

TEST_P(InstallTest, WithoutARecordAHookListIsNeverRemoved) {
    // Byte-identical to what install would write, but no install recorded it.
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    spit(env_.home / ".claude" / "settings.json", "{}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    fs::remove_all(records_);
    const auto done = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_TRUE(done);
    EXPECT_NE(slurp(env_.home / ".claude" / "settings.json").find("PreToolUse"), std::string::npos)
        << "a list nobody recorded may be the user's";
}

TEST_P(InstallTest, HooksRefuseAnExistingPreToolUseList) {
    const std::string mine = "{\"hooks\": {\"PreToolUse\": [{\"matcher\": \"Bash\"}]}}";
    spit(env_.home / ".claude" / "settings.json", mine);
    const auto done = ulsp::install::install_client(
        plan_client("claude", env_, launch_, true).value(), records_, false);
    ASSERT_FALSE(done);
    EXPECT_NE(std::string(done.error().what()).find("packaging/agents/claude-code/hooks.json"),
              std::string::npos)
        << done.error().what();
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json"), mine);
    EXPECT_FALSE(plan_client("codex", env_, launch_, true)) << "hooks are Claude Code's";
}

TEST(EngineInstallClients, PlatformPathsAndUnknownClients) {
    Environment mac;
    mac.platform = Platform::macos;
    mac.home = "/Users/u";
    mac.config = "/Users/u/.config";
    const LaunchCommand launch{"ulsp", {}};
    EXPECT_EQ(plan_client("vscode", mac, launch).value().edits[0].file,
              fs::path("/Users/u/Library/Application Support/Code/User/mcp.json"));
    Environment win;
    win.platform = Platform::windows;
    win.appdata = "C:/Users/u/AppData/Roaming";
    EXPECT_EQ(plan_client("zed", win, launch).value().edits[0].file,
              fs::path("C:/Users/u/AppData/Roaming/Zed/settings.json"));
    const auto unknown = plan_client("emacs", mac, launch);
    ASSERT_FALSE(unknown);
    EXPECT_NE(std::string(unknown.error().what()).find("claude, codex"), std::string::npos);
}

TEST(EngineInstallClients, NpmInstallsLaunchThroughNpx) {
    const auto npm = ulsp::install::launch_command(
        "/home/u/.npm/_npx/9/node_modules/@developerz.ai/ulsp-linux-x64/bin/ulsp");
    EXPECT_EQ(npm.command, "npx");
    EXPECT_EQ(npm.args.front(), "-y");
    EXPECT_EQ(npm.args[1], "@developerz.ai/ulsp@latest");
    EXPECT_EQ(ulsp::install::hook_command(npm),
              "npx -y @developerz.ai/ulsp@latest hook pre-tool-use");
    EXPECT_EQ(ulsp::install::hook_command({"/Apps/My Tools/it's/ulsp", {"serve"}}),
              "'/Apps/My Tools/it'\\''s/ulsp' hook pre-tool-use");
    const auto direct = ulsp::install::launch_command("/home/u/.local/bin/ulsp");
    EXPECT_EQ(direct.command, "/home/u/.local/bin/ulsp");
    EXPECT_EQ(direct.args, (std::vector<std::string>{"serve", "--mcp"}));
}

// The command table is below this library and cannot ask it: they agree here.
TEST(EngineInstallCommand, TheCommandLineOffersEveryClientAndNoOther) {
    const auto names = ulsp::install::client_names();
    for (const std::string_view verb : {"install", "uninstall"}) {
        const auto* client = ulsp::cli::find_command(verb)->flag("--client");
        ASSERT_NE(client, nullptr);
        EXPECT_EQ(client->choices, std::vector<std::string_view>(names.begin(), names.end()));
    }
}

// `[mcp_servers.ulsp]` appended to any of these makes a file Codex cannot read.
TEST_P(InstallTest, ACodexConfigThatCannotTakeTheTableIsLeftAsItIs) {
    const auto file = env_.codex_home / "config.toml";
    const auto refused = [&](const std::string& text) {
        spit(file, text);
        const auto done = ulsp::install::install_client(plan("codex"), records_, false);
        EXPECT_FALSE(done) << text;
        EXPECT_EQ(slurp(file), text);
        EXPECT_FALSE(fs::exists(records_ / "codex")) << text;
        return done ? std::string() : std::string(done.error().what());
    };
    for (const std::string has_it :
         {"[mcp_servers]\nulsp = { command = \"mine\" }\n", "mcp_servers.ulsp.command = \"mine\"\n",
          "[ mcp_servers . \"ulsp\" ]\ncommand = \"mine\"\n"}) {
        EXPECT_NE(refused(has_it).find("already configured"), std::string::npos) << has_it;
    }
    const auto closed = refused("a = 1\nmcp_servers = { docs = { command = \"d\" } }\n");
    EXPECT_NE(closed.find("line 2"), std::string::npos) << closed;
    EXPECT_NE(closed.find("ulsp = { command = \"/opt/ulsp/bin/ulsp\", args = [\"serve\", "
                          "\"--mcp\"] }"),
              std::string::npos)
        << closed;
    EXPECT_NE(refused("a = \"no end\n").find("line 1"), std::string::npos);

    spit(file, "mcp_servers.docs.command = \"d\"\n");
    install("codex");
    EXPECT_NE(slurp(file).find("[mcp_servers.ulsp]"), std::string::npos);
    uninstall("codex");
    EXPECT_EQ(slurp(file), "mcp_servers.docs.command = \"d\"\n");
}

// What `ulsp doctor` says of each client.
TEST_P(InstallTest, AClientsSetupIsReadFromItsOwnFile) {
    using State = ulsp::cli::ClientSetup::State;
    const auto state_of = [&](std::string_view client, const ulsp::install::LaunchCommand& launch) {
        for (const auto& setup : ulsp::install::client_setups(env_, launch, records_)) {
            if (setup.client == client) {
                return setup.state;
            }
        }
        ADD_FAILURE() << client;
        return State::absent;
    };
    EXPECT_EQ(state_of("claude", launch_), State::absent);
    EXPECT_EQ(state_of("codex", launch_), State::absent);
    install("claude");
    install("codex");
    EXPECT_EQ(state_of("claude", launch_), State::current);
    EXPECT_EQ(state_of("codex", launch_), State::current);
    auto older = launch_;
    older.args.emplace_back("--an-argument-of-another-version");
    EXPECT_EQ(state_of("claude", older), State::outdated);

    // What 1.0.0 wrote for an npm install: npx may run an old copy of a bare name for good.
    const auto npm = ulsp::install::launch_command("/n/node_modules/@developerz.ai/x/bin/ulsp");
    auto bare = npm;
    bare.args.at(1) = "@developerz.ai/ulsp";
    const auto recorded = ulsp::install::plan_client("cursor", env_, bare).value();
    ASSERT_TRUE(ulsp::install::install_client(recorded, records_, false));
    EXPECT_EQ(state_of("cursor", npm), State::outdated);
    const auto now = ulsp::install::plan_client("cursor", env_, npm).value();
    ASSERT_TRUE(ulsp::install::install_client(now, records_, false));
    EXPECT_EQ(state_of("cursor", npm), State::current);
    ASSERT_TRUE(ulsp::install::uninstall_client(now, records_, false));

    spit(env_.codex_home / "config.toml", "");
    EXPECT_EQ(state_of("codex", launch_), State::absent) << "recorded, and gone from the file";
    spit(env_.home / ".cursor" / "mcp.json", R"({"mcpServers":{"ulsp":{"command":"mine"}}})");
    EXPECT_EQ(state_of("cursor", launch_), State::by_hand);
    spit(env_.codex_home / "config.toml", "mcp_servers.ulsp.command = \"mine\"\n");
    EXPECT_EQ(state_of("codex", launch_), State::by_hand);
    // What 1.2.0 made of an inline table.
    spit(env_.codex_home / "config.toml",
         "mcp_servers = {}\n\n# >>> ulsp (remove with `ulsp uninstall --client codex`) >>>\n"
         "[mcp_servers.ulsp]\n# <<< ulsp <<<\n");
    EXPECT_EQ(state_of("codex", launch_), State::unreadable);
    spit(env_.config / "zed" / "settings.json", "{ not json");
    EXPECT_EQ(state_of("zed", launch_), State::unreadable);
}

} // namespace
