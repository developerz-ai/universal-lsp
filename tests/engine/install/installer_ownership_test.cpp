// What uninstall may touch: only what the record proves install wrote
// (the state machine in engine/install/installer.hpp).
#include "engine/update/verify.hpp"
#include "install/config_file.hpp"
#include "installer_fixture.hpp"

namespace {

using namespace ulsp::test::install_fixture;

class InstallOwnershipTest : public InstallFixture {};

INSTANTIATE_TEST_SUITE_P(Umask, InstallOwnershipTest, ulsp::test::umasks());
using ulsp::install::install_client;
using ulsp::install::InstallStep;
using ulsp::install::uninstall_client;

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

void replace_once(std::string& text, std::string_view from, std::string_view to) {
    const auto at = text.find(from);
    ASSERT_NE(at, std::string::npos) << from << " in " << text;
    text.replace(at, from.size(), to);
}

/// As an editor saves: a new file renamed over the old one.
void save_atomically(const fs::path& file, std::string_view bytes) {
    const auto staged = file.parent_path() / "editor.tmp";
    spit(staged, bytes);
    fs::rename(staged, file);
}

TEST_P(InstallOwnershipTest, AFileAnotherProcessCreatedWithThePlannedBytesIsNotDeleted) {
    const auto file = env_.home / ".cursor" / "mcp.json";
    install("cursor");
    const auto planned = slurp(file);
    uninstall("cursor");
    ASSERT_FALSE(fs::exists(file));

    const auto refused = install_client(plan("cursor"), records_, false,
                                        [&](InstallStep step, const fs::path& path) {
                                            if (step == InstallStep::journaled) {
                                                spit(path, planned);
                                            }
                                        });
    ASSERT_FALSE(refused);
    const auto report = uninstall("cursor");
    ASSERT_TRUE(fs::exists(file)) << report;
    EXPECT_EQ(slurp(file), planned);
    EXPECT_TRUE(contains(report, "left " + file.string())) << report;
    EXPECT_TRUE(contains(report, "by hand")) << report;
    EXPECT_FALSE(fs::exists(records_ / "cursor"));
}

TEST_P(InstallOwnershipTest, AConfigSwappedForASymlinkWhileItIsReadDoesNotLeakItsTarget) {
    const auto file = env_.home / ".claude.json";
    const auto target = env_.home / "elsewhere.json";
    spit(file, "{\"mine\": 1}\n");
    spit(target, "{\"secret\": 1}\n");
    std::error_code ec;
    const auto done = install_client(plan("claude"), records_, false,
                                     [&](InstallStep step, const fs::path& path) {
                                         if (step == InstallStep::opened && path == file) {
                                             fs::rename(file, env_.home / "aside.json");
                                             fs::create_symlink(target, file, ec);
                                         }
                                     });
    if (ec) {
        GTEST_SKIP() << ec.message();
    }
    EXPECT_FALSE(done);
    for (const auto& [name, bytes] : snapshot(root_.path() / "state")) {
        EXPECT_FALSE(contains(bytes, "secret")) << name;
    }
    EXPECT_TRUE(fs::is_symlink(file));
    EXPECT_EQ(slurp(target), "{\"secret\": 1}\n");
}

TEST_P(InstallOwnershipTest, AnotherFileWithTheInstalledBytesLosesOnlyTheEntry) {
    const auto file = env_.home / ".cursor" / "mcp.json";
    install("cursor");
    save_atomically(file, slurp(file));
    const auto report = uninstall("cursor");
    ASSERT_TRUE(fs::exists(file)) << "deleted a file install did not create: " << report;
    EXPECT_FALSE(contains(slurp(file), "ulsp"));
    EXPECT_TRUE(contains(report, "removed only the ulsp entry")) << report;
}

// Where the filesystem has no creation time, a new file may have the old one's number.
TEST_P(InstallOwnershipTest, ABareInodeNumberProvesNoFile) {
    EXPECT_TRUE(ulsp::install::same_file("42:1700000000.5", "42:1700000000.5"));
    EXPECT_FALSE(ulsp::install::same_file("42:1700000000.5", "42:1700000001.5"));
    EXPECT_FALSE(ulsp::install::same_file("42", "42"));
    EXPECT_FALSE(ulsp::install::same_file("", ""));
}

TEST_P(InstallOwnershipTest, OnlyAnEmptyDirectoryIsEverRemovedByName) {
    const auto file = root_.write("file", "mine");
    const auto full = root_.path() / "full";
    spit(full / "file", "mine");
    const auto empty = root_.path() / "empty";
    fs::create_directory(empty);
    for (const auto& path : {file, full, empty}) {
        ulsp::install::remove_empty_directory(path);
    }
    EXPECT_EQ(slurp(file), "mine");
    EXPECT_EQ(slurp(full / "file"), "mine");
    EXPECT_FALSE(fs::exists(empty));
}

TEST_P(InstallOwnershipTest, ADirectoryMadeByTheUserAfterThePlanIsNotRemoved) {
    const auto directory = env_.home / ".cursor";
    ASSERT_TRUE(
        install_client(plan("cursor"), records_, false, [&](InstallStep step, const fs::path&) {
            if (step == InstallStep::saved) {
                fs::create_directory(directory);
            }
        }));
    uninstall("cursor");
    EXPECT_TRUE(fs::is_directory(directory));
    EXPECT_TRUE(fs::is_empty(directory));
}

TEST_P(InstallOwnershipTest, ADirectoryMadeAgainByTheUserIsNotRemoved) {
    const auto directory = env_.home / ".cursor";
    install("cursor");
    fs::rename(directory, env_.home / "old"); // keeps its inode number in use
    fs::create_directory(directory);
    uninstall("cursor");
    EXPECT_TRUE(fs::is_directory(directory));
}

TEST_P(InstallOwnershipTest, AFileReplacedAfterUninstallReadItIsNotDeleted) {
    const auto file = env_.home / ".cursor" / "mcp.json";
    install("cursor");
    const auto installed = slurp(file);
    const auto done = uninstall_client(plan("cursor"), records_, false,
                                       [&](InstallStep step, const fs::path& path) {
                                           if (step == InstallStep::staged) {
                                               save_atomically(path, installed);
                                           }
                                       });
    EXPECT_FALSE(done);
    EXPECT_EQ(slurp(file), installed);
}

TEST_P(InstallOwnershipTest, AnEntryTheUserEditedIsLeftAndReported) {
    const auto file = env_.home / ".cursor" / "mcp.json";
    install("cursor");
    auto edited = slurp(file);
    replace_once(edited, "/opt/ulsp/bin/ulsp", "/opt/mine/ulsp");
    spit(file, edited);
    const auto markdown = env_.codex_home / "AGENTS.md";
    install("codex");
    auto instructions = slurp(markdown);
    replace_once(instructions, "## ulsp", "## My own words about ulsp");
    spit(markdown, instructions);

    const auto report = uninstall("cursor") + uninstall("codex");
    EXPECT_EQ(slurp(file), edited);
    EXPECT_EQ(slurp(markdown), instructions);
    EXPECT_TRUE(contains(report, "mcpServers.ulsp changed since install")) << report;
    EXPECT_TRUE(contains(report, "ulsp block changed since install")) << report;
    EXPECT_FALSE(fs::exists(env_.codex_home / "config.toml"));
}

TEST_P(InstallOwnershipTest, WithoutARecordAnEntryIsLeftAndReported) {
    for (const std::string_view client : ulsp::install::client_names()) {
        install(client);
    }
    fs::remove_all(records_);
    const auto before = snapshot(env_.home);
    for (const std::string_view client : ulsp::install::client_names()) {
        const auto report = uninstall(client);
        EXPECT_TRUE(contains(report, "left ")) << report;
        EXPECT_TRUE(contains(report, "by hand")) << report;
    }
    EXPECT_EQ(snapshot(env_.home), before);
}

/// record.json as v0.2 wrote it: before publishing, with no proof of it.
std::string released_record(const fs::path& file, bool existed, std::string_view installed) {
    return "{\"files\":[{\"path\":" + ulsp::install::json_quote(file.string()) +
           ",\"existed\":" + (existed ? "true" : "false") + ",\"installed_sha256\":\"" +
           ulsp::update::sha256_hex(installed) +
           "\",\"created_container\":true,\"created_dirs\":[]}]}\n";
}

TEST_P(InstallOwnershipTest, ARecordFromAnOlderReleaseStillUninstalls) {
    const auto file = env_.home / ".cursor" / "mcp.json";
    const auto record = records_ / "cursor" / "record.json";
    const std::string original = "{\n  \"theme\": 1\n}\n";

    install("cursor");
    spit(record, released_record(file, false, slurp(file)));
    uninstall("cursor");
    EXPECT_FALSE(fs::exists(file));

    spit(file, original);
    install("cursor");
    const auto installed = slurp(file);
    spit(record, released_record(file, true, installed));
    uninstall("cursor");
    EXPECT_EQ(slurp(file), original);

    install("cursor");
    spit(record, released_record(file, true, installed));
    auto changed = installed;
    replace_once(changed, "\"theme\": 1", "\"theme\": 2");
    save_atomically(file, changed);
    uninstall("cursor");
    EXPECT_EQ(slurp(file), "{\n  \"theme\": 2\n}\n");

    // Another binary plans another entry: nothing says what the old one wrote.
    spit(file, original);
    install("cursor");
    spit(record, released_record(file, true, installed));
    save_atomically(file, changed);
    launch_.command = "/usr/local/bin/ulsp";
    const auto report = uninstall("cursor");
    EXPECT_EQ(slurp(file), changed);
    EXPECT_TRUE(contains(report, "by hand")) << report;
}

} // namespace
