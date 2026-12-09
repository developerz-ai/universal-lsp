// `ulsp install --client` / `uninstall` against a throwaway home directory:
// the round trip leaves every file byte-identical (slice 21's contract).
#include "engine/install/clients.hpp"
#include "engine/install/command.hpp"
#include "engine/install/installer.hpp"
#include "install/config_publication.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace {

namespace fs = std::filesystem;
using ulsp::install::Environment;
using ulsp::install::LaunchCommand;
using ulsp::install::plan_client;
using ulsp::install::Platform;

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

void spit(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << bytes;
}

/// Every file (with its bytes) and directory under `root`.
std::map<std::string, std::string> snapshot(const fs::path& root) {
    std::map<std::string, std::string> tree;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const std::string rel = fs::relative(entry.path(), root).generic_string();
        tree[rel] = entry.is_directory() ? "<dir>" : slurp(entry.path());
    }
    return tree;
}

class InstallTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() /
                ("ulsp-install-" +
                 std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
        fs::remove_all(root_);
        env_.platform = Platform::linux_like;
        env_.home = root_ / "home";
        env_.config = env_.home / ".config";
        env_.codex_home = env_.home / ".codex";
        env_.appdata = env_.home / "AppData";
        records_ = root_ / "state" / "install";
        fs::create_directories(env_.home);
#if !defined(_WIN32)
        fs::permissions(root_, fs::perms::owner_all);
#endif
    }

    void TearDown() override { fs::remove_all(root_); }

    ulsp::install::ClientPlan plan(std::string_view client) const {
        return plan_client(client, env_, launch_).value();
    }

    std::string install(std::string_view client, bool dry_run = false) const {
        const auto done = ulsp::install::install_client(plan(client), records_, dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    std::string uninstall(std::string_view client, bool dry_run = false) const {
        const auto done = ulsp::install::uninstall_client(plan(client), records_, dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    fs::path root_;
    Environment env_;
    fs::path records_;
    LaunchCommand launch_{"/opt/ulsp/bin/ulsp", {"serve", "--mcp", "--no-daemon"}};
};

TEST_F(InstallTest, RoundTripIntoAnEmptyHomeLeavesNothingBehind) {
    for (const std::string_view client : ulsp::install::client_names()) {
        const auto before = snapshot(env_.home);
        install(client);
        EXPECT_NE(snapshot(env_.home), before) << client;
        uninstall(client);
        EXPECT_EQ(snapshot(env_.home), before) << client;
        EXPECT_FALSE(fs::exists(records_ / client)) << client;
    }
}

TEST_F(InstallTest, RoundTripOverExistingConfigIsByteIdentical) {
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

TEST_F(InstallTest, WritesTheLaunchCommandEachClientExpects) {
    for (const std::string_view client : ulsp::install::client_names()) {
        install(client);
    }
    const std::string claude = slurp(env_.home / ".claude.json");
    EXPECT_NE(claude.find("\"command\": \"/opt/ulsp/bin/ulsp\""), std::string::npos);
    EXPECT_NE(claude.find("\"args\": [\"serve\", \"--mcp\", \"--no-daemon\"]"), std::string::npos);
    EXPECT_NE(slurp(env_.codex_home / "config.toml").find("[mcp_servers.ulsp]\ncommand = "),
              std::string::npos);
    EXPECT_NE(slurp(env_.config / "opencode" / "opencode.json")
                  .find("\"command\": [\"/opt/ulsp/bin/ulsp\", \"serve\""),
              std::string::npos);
    EXPECT_NE(slurp(env_.config / "zed" / "settings.json").find("\"context_servers\""),
              std::string::npos);
    EXPECT_NE(slurp(env_.home / ".claude" / "CLAUDE.md").find("explore"), std::string::npos);
}

TEST_F(InstallTest, AFileChangedSinceInstallLosesOnlyTheUlspEntry) {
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

TEST_F(InstallTest, DryRunPrintsTheDiffAndWritesNothing) {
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

TEST_F(InstallTest, InstallingTwiceIsReportedNotRepeated) {
    install("zed");
    const auto once = snapshot(env_.home);
    EXPECT_NE(install("zed").find("already installed"), std::string::npos);
    EXPECT_EQ(snapshot(env_.home), once);
}

TEST_F(InstallTest, UninstallWithoutAnInstallIsANoOp) {
    spit(env_.home / ".cursor" / "mcp.json", "{\"mcpServers\": {}}");
    const auto before = snapshot(env_.home);
    EXPECT_NE(uninstall("cursor").find("not installed"), std::string::npos);
    EXPECT_EQ(snapshot(env_.home), before);
}

TEST_F(InstallTest, AnEntryTheUserWroteIsNeverOverwritten) {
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

TEST_F(InstallTest, HooksRoundTripAndNeverTouchTheUsersOwnHooks) {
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

TEST_F(InstallTest, HookInstalledFromAnotherBinaryIsStillOurs) {
    spit(env_.home / ".claude" / "settings.json", "{\n  \"model\": \"opus\"\n}\n");
    ASSERT_TRUE(ulsp::install::install_client(plan_client("claude", env_, launch_, true).value(),
                                              records_, false));
    std::string edited = slurp(env_.home / ".claude" / "settings.json");
    edited.replace(edited.find("\"opus\""), 6, "\"sonnet\"");
    spit(env_.home / ".claude" / "settings.json", edited);
    // Uninstalled by a ulsp at another path: its regenerated hook differs, the
    // digest recorded at install still says the hook is ours.
    const LaunchCommand moved{"/usr/local/bin/ulsp", {"serve", "--mcp", "--no-daemon"}};
    const auto done = ulsp::install::uninstall_client(
        plan_client("claude", env_, moved, true).value(), records_, false);
    ASSERT_TRUE(done);
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json"), "{\n  \"model\": \"sonnet\"\n}\n");
}

TEST_F(InstallTest, AnEscapedHookKeyIsStillTheUsers) {
    const std::string mine = "{\"hooks\": {\"\\u0050reToolUse\": [{\"matcher\": \"Bash\"}]}}";
    spit(env_.home / ".claude" / "settings.json", mine);
    EXPECT_FALSE(ulsp::install::install_client(plan_client("claude", env_, launch_, true).value(),
                                               records_, false));
    EXPECT_EQ(slurp(env_.home / ".claude" / "settings.json"), mine);
}

TEST_F(InstallTest, AnUnreadableConfigAbortsInsteadOfBeingReplaced) {
    // A directory where the file should be: it exists and cannot be read as text.
    fs::create_directories(env_.home / ".claude.json");
    const auto done = ulsp::install::install_client(plan("claude"), records_, false);
    ASSERT_FALSE(done);
    EXPECT_NE(std::string(done.error().what()).find("exists but cannot be read"), std::string::npos)
        << done.error().what();
    EXPECT_TRUE(fs::is_directory(env_.home / ".claude.json"));
}

TEST_F(InstallTest, StagingNeverTouchesAFileOfTheUsers) {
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

TEST_F(InstallTest, ASymlinkedConfigIsRefused) {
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

TEST_F(InstallTest, UninstallDoesNotRecoverAnActiveCapture) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    spit(file, "{}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const auto installed = slurp(file);
    ulsp::install::ConfigPublication change(file, "{}\n");
    ASSERT_TRUE(change.capture(installed));

    const auto undo = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_FALSE(undo);
    EXPECT_FALSE(fs::exists(file));
    EXPECT_EQ(slurp(change.backup()), installed);
    ASSERT_TRUE(change.finish());
}

TEST_F(InstallTest, UninstallRestoresAnInterruptedConfigCapture) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    const std::string original = "{\n  \"model\": \"opus\"\n}\n";
    spit(file, original);
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const auto installed = slurp(file);
    fs::path backup;
    {
        ulsp::install::ConfigPublication change(file, original);
        ASSERT_TRUE(change.capture(installed));
        backup = change.backup();
    }
    EXPECT_FALSE(fs::exists(file));
    EXPECT_EQ(slurp(backup), installed);
    EXPECT_EQ(slurp(backup.parent_path() / "destination"), "settings.json\n");
    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(slurp(file), original);
}

#if !defined(_WIN32)
TEST_F(InstallTest, AConfigSaveFromAnOpenEditorRemainsRecoverable) {
    const auto file = env_.home / ".claude.json";
    spit(file, "{}\n");
    std::ofstream editor(file, std::ios::binary | std::ios::app);
    ASSERT_TRUE(editor);

    fs::path retained;
    {
        ulsp::install::ConfigPublication change(file, "{\"new\":true}\n");
        ASSERT_TRUE(change.capture("{}\n"));
        retained = change.backup();
        ASSERT_TRUE(change.finish());
    }
    editor << "// editor saved after publication\n";
    editor.close();

    EXPECT_EQ(slurp(file), "{\"new\":true}\n");
    EXPECT_EQ(slurp(retained), "{}\n// editor saved after publication\n");
}
#endif

TEST_F(InstallTest, UninstallResumesAnInterruptedCaptureOfEditedSettings) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    spit(file, "{\"model\":\"opus\"}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    auto edited = slurp(file);
    edited.replace(edited.find("opus"), 4, "sonnet");
    spit(file, edited);
    {
        ulsp::install::ConfigPublication change(file, "{\"model\":\"sonnet\"}\n");
        ASSERT_TRUE(change.capture(edited));
    }
    ASSERT_FALSE(fs::exists(file));
    const auto result = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_TRUE(result) << result.error().what();
    EXPECT_EQ(slurp(file), "{\"model\":\"sonnet\"}\n");
}

TEST_F(InstallTest, UninstallRecoversPublishedEditsFromAPendingRecord) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto settings = env_.home / ".claude" / "settings.json";
    spit(settings, "{\n  \"model\": \"opus\"\n}\n");
    const auto before = snapshot(env_.home);
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));

    const auto record = records_ / "claude" / "record.json";
    auto pending = slurp(record);
    const std::string applied = "\"applied\":true";
    ASSERT_NE(pending.find(applied), std::string::npos);
    for (auto at = pending.find(applied); at != std::string::npos; at = pending.find(applied, at)) {
        pending.replace(at, applied.size(), "\"applied\":false");
    }
    spit(record, pending);

    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(snapshot(env_.home), before);
    EXPECT_FALSE(fs::exists(record));
}

TEST_F(InstallTest, UnappliedRecordDoesNotClaimAUsersEntry) {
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

TEST_F(InstallTest, WithoutARecordUninstallSkipsASymlinkedHookConfig) {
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

TEST_F(InstallTest, WithoutARecordAHookListIsNeverRemoved) {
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

TEST_F(InstallTest, HooksRefuseAnExistingPreToolUseList) {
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
    EXPECT_EQ(npm.args[1], "@developerz.ai/ulsp");
    EXPECT_EQ(ulsp::install::hook_command(npm), "npx -y @developerz.ai/ulsp hook pre-tool-use");
    EXPECT_EQ(ulsp::install::hook_command({"/Apps/My Tools/it's/ulsp", {"serve"}}),
              "'/Apps/My Tools/it'\\''s/ulsp' hook pre-tool-use");
    const auto direct = ulsp::install::launch_command("/home/u/.local/bin/ulsp");
    EXPECT_EQ(direct.command, "/home/u/.local/bin/ulsp");
    EXPECT_EQ(direct.args, (std::vector<std::string>{"serve", "--mcp", "--no-daemon"}));
}

TEST(EngineInstallCommand, ParsesFlags) {
    const std::array<std::string_view, 4> args{"uninstall", "--client", "codex", "--dry-run"};
    const auto parsed = ulsp::install::parse_install_command(args);
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed.value().uninstall);
    EXPECT_EQ(parsed.value().client, "codex");
    EXPECT_TRUE(parsed.value().dry_run);
    const std::array<std::string_view, 1> bare{"install"};
    EXPECT_FALSE(ulsp::install::parse_install_command(bare));
    const std::array<std::string_view, 4> hooks{"install", "--client", "claude", "--hooks"};
    EXPECT_TRUE(ulsp::install::parse_install_command(hooks).value().hooks);
    const std::array<std::string_view, 2> unknown{"install", "--force"};
    EXPECT_FALSE(ulsp::install::parse_install_command(unknown));
}

} // namespace
