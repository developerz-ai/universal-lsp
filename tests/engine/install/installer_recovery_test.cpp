#include "install/config_publication.hpp"
#include "installer_fixture.hpp"

#include <optional>

namespace {

using namespace ulsp::test::install_fixture;

class InstallRecoveryTest : public InstallFixture {};

INSTANTIATE_TEST_SUITE_P(Umask, InstallRecoveryTest, ulsp::test::umasks());

std::string operation(const fs::path& record) {
    const auto contents = slurp(record);
    constexpr std::string_view key = "\"operation\":\"";
    const auto at = contents.find(key);
    if (at == std::string::npos) {
        return {};
    }
    const auto start = at + key.size();
    return contents.substr(start, contents.find('"', start) - start);
}

TEST_P(InstallRecoveryTest, UninstallDoesNotRecoverAnActiveCapture) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    spit(file, "{}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const auto installed = slurp(file);
    const auto id = operation(records_ / "claude" / "record.json");
    ASSERT_FALSE(id.empty());
    ulsp::install::ConfigPublication change(file, std::nullopt, {}, id);
    ASSERT_TRUE(change.capture(installed));

    const auto undo = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_FALSE(undo);
    EXPECT_FALSE(fs::exists(file));
    EXPECT_EQ(slurp(change.backup()), installed);
    ASSERT_TRUE(change.finish());
}

TEST_P(InstallRecoveryTest, UninstallRestoresAnInterruptedConfigCapture) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    const std::string original = "{\n  \"model\": \"opus\"\n}\n";
    spit(file, original);
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const auto installed = slurp(file);
    const auto id = operation(records_ / "claude" / "record.json");
    ASSERT_FALSE(id.empty());
    fs::path backup;
    {
        ulsp::install::ConfigPublication change(file, std::nullopt, {}, id);
        ASSERT_TRUE(change.capture(installed));
        backup = change.backup();
    }
    EXPECT_FALSE(fs::exists(file));
    EXPECT_EQ(slurp(backup), installed);
    EXPECT_EQ(slurp(backup.parent_path() / "destination"), "settings.json\n" + id);
    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(slurp(file), original);
}

#if !defined(_WIN32)
TEST_P(InstallRecoveryTest, AConfigSaveFromAnOpenEditorRemainsRecoverable) {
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

TEST_P(InstallRecoveryTest, UninstallResumesAnInterruptedCaptureOfEditedSettings) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    spit(file, "{\"model\":\"opus\"}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const auto id = operation(records_ / "claude" / "record.json");
    ASSERT_FALSE(id.empty());
    auto edited = slurp(file);
    edited.replace(edited.find("opus"), 4, "sonnet");
    spit(file, edited);
    {
        ulsp::install::ConfigPublication change(file, std::nullopt, {}, id);
        ASSERT_TRUE(change.capture(edited));
    }
    ASSERT_FALSE(fs::exists(file));
    const auto result = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_TRUE(result) << result.error().what();
    EXPECT_EQ(slurp(file), "{\"model\":\"sonnet\"}\n");
}

TEST_P(InstallRecoveryTest, UninstallRecoversPublishedEditsFromAPendingRecord) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto settings = env_.home / ".claude" / "settings.json";
    spit(settings, "{\n  \"model\": \"opus\"\n}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));

    const auto record = records_ / "claude" / "record.json";
    auto pending = slurp(record);
    const std::string applied = "\"applied\":true";
    ASSERT_NE(pending.find(applied), std::string::npos);
    for (auto at = pending.find(applied); at != std::string::npos; at = pending.find(applied, at)) {
        pending.replace(at, applied.size(), "\"applied\":false");
    }
    spit(record, pending);
    auto edited = slurp(settings);
    ASSERT_NE(edited.find("opus"), std::string::npos);
    edited.replace(edited.find("opus"), 4, "sonnet");
    spit(settings, edited);

    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(slurp(settings), "{\n  \"model\": \"sonnet\"\n}\n");
    EXPECT_FALSE(fs::exists(record));
}

TEST_P(InstallRecoveryTest, APreviousInstallCaptureCannotReappearDuringALaterUninstall) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    const auto record = records_ / "claude" / "record.json";
    spit(file, "{\"model\":\"old\"}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const auto first = operation(record);
    ASSERT_FALSE(first.empty());
    fs::path previous;
    {
        const auto installed = slurp(file);
        ulsp::install::ConfigPublication edit(file, std::nullopt, {}, first);
        ASSERT_TRUE(edit.capture(installed));
        spit(file, "{\"model\":\"new\"}\n");
        ASSERT_FALSE(edit.finish());
        previous = edit.backup();
    }
    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    ASSERT_NE(operation(record), first);
    ASSERT_TRUE(fs::remove(file));
    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_FALSE(fs::exists(file));
    EXPECT_TRUE(fs::exists(previous));
}

TEST_P(InstallRecoveryTest, AConflictBackupDoesNotInterfereWithAnInterruptedRetry) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    const auto record = records_ / "claude" / "record.json";
    spit(file, "{\"model\":\"old\"}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    const auto id = operation(record);
    ASSERT_FALSE(id.empty());
    const auto installed = slurp(file);
    auto edited = installed;
    ASSERT_NE(edited.find("old"), std::string::npos);
    edited.replace(edited.find("old"), 3, "new");
    fs::path previous;
    {
        ulsp::install::ConfigPublication removal(file, std::nullopt, {}, id);
        ASSERT_TRUE(removal.capture(installed));
        spit(file, edited);
        ASSERT_FALSE(removal.finish());
        previous = removal.backup();
    }
    {
        ulsp::install::ConfigPublication retry(file, std::nullopt, {}, id);
        ASSERT_TRUE(retry.capture(edited));
    }
    EXPECT_FALSE(fs::exists(file));

    const auto done = ulsp::install::uninstall_client(hooked, records_, false);
    ASSERT_TRUE(done) << done.error().what();
    EXPECT_EQ(slurp(file), "{\"model\":\"new\"}\n");
    EXPECT_EQ(slurp(previous), installed);
}

TEST_P(InstallRecoveryTest, ReindentingAnOwnedHookDoesNotChangeItsOwnership) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    spit(file, "{\"model\":\"existing\"}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    auto edited = slurp(file);
    const auto hook = edited.find("PreToolUse");
    ASSERT_NE(hook, std::string::npos);
    const auto start = edited.find('[', hook);
    ASSERT_NE(start, std::string::npos);
    edited.insert(start + 1, "\n    ");
    spit(file, edited);

    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(slurp(file), "{\"model\":\"existing\"}\n");
}

TEST_P(InstallRecoveryTest, ReorderingOwnedHookFieldsKeepsOwnership) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    spit(file, "{\"model\":\"existing\"}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    auto edited = slurp(file);
    constexpr std::string_view ordered = "\"type\": \"command\", \"command\": ";
    const auto fields = edited.find(ordered);
    ASSERT_NE(fields, std::string::npos);
    const auto timeout = edited.find(", \"timeout\":", fields + ordered.size());
    ASSERT_NE(timeout, std::string::npos);
    const auto original_command =
        edited.substr(fields + ordered.size(), timeout - fields - ordered.size());
    edited.replace(fields, timeout - fields,
                   "\"command\": " + original_command + ", \"type\": \"command\"");
    spit(file, edited);

    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(slurp(file), "{\"model\":\"existing\"}\n");
}

TEST_P(InstallRecoveryTest, ChangingWhitespaceInsideAnOwnedHookCommandChangesOwnership) {
    const auto hooked = plan_client("claude", env_, launch_, true).value();
    const auto file = env_.home / ".claude" / "settings.json";
    spit(file, "{\"model\":\"existing\"}\n");
    ASSERT_TRUE(ulsp::install::install_client(hooked, records_, false));
    auto edited = slurp(file);
    constexpr std::string_view command = "\"command\": \"";
    const auto start = edited.find(command);
    ASSERT_NE(start, std::string::npos);
    edited.insert(start + command.size(), " ");
    spit(file, edited);

    ASSERT_TRUE(ulsp::install::uninstall_client(hooked, records_, false));
    EXPECT_EQ(slurp(file), edited);
}

TEST_P(InstallRecoveryTest, ClientOperationsUseTheSameLeaseFromStartThroughCleanup) {
    const auto claude = plan("claude");
    const auto record = records_ / "claude" / "record.json";
    {
        const ulsp::install::ClientInstallLock held(
            records_.parent_path() / "install-locks" / "claude", false);
        EXPECT_FALSE(ulsp::install::install_client(claude, records_, false));
        EXPECT_FALSE(ulsp::install::uninstall_client(claude, records_, false));
        EXPECT_FALSE(fs::exists(record));
        EXPECT_TRUE(ulsp::install::install_client(claude, records_, true));
    }
    ASSERT_TRUE(ulsp::install::install_client(claude, records_, false));
    {
        const ulsp::install::ClientInstallLock held(
            records_.parent_path() / "install-locks" / "claude", false);
        EXPECT_FALSE(ulsp::install::uninstall_client(claude, records_, false));
        EXPECT_TRUE(fs::exists(record));
    }
    EXPECT_TRUE(ulsp::install::uninstall_client(claude, records_, false));
}

} // namespace
