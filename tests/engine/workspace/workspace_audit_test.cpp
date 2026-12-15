// Two promises of the workspace, with the kernel faked: a file left out for its
// size or its bytes is recorded with a reason, never dropped silently; and a
// directory is watched before it is listed, so a file created in that gap is
// seen by one or the other.
#include "../core/temp_dir.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;
using ulsp::test::FakeKernel;

struct Fixture {
    ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    ulsp::core::FakeClock clock;
    FakeKernel kernel;

    Fixture() { clock.advance(std::chrono::hours(24 * 365 * 100)); }

    void file(const std::string& rel, const std::string& text) const {
        fs::create_directories((dir.path() / rel).parent_path());
        dir.write(rel, text);
    }

    Workspace open() {
        return Workspace(dir.path(), pool, clock, ulsp::test::fake_watcher(kernel),
                         GitEnv{dir.path() / "no-home", {}});
    }
};

const std::string binary_bytes = std::string("\x89PNG\r\n", 6) + std::string(4, '\0') + "IHDR";

std::vector<std::string> skipped_paths(const Workspace& ws) {
    std::vector<std::string> out;
    for (const auto& [path, file] : ws.skipped()) {
        out.push_back(path);
    }
    return out;
}

TEST(EngineWorkspaceAudit, BinaryIsANulByteInTheFirstEightThousandBytes) {
    EXPECT_TRUE(looks_binary(binary_bytes));
    EXPECT_TRUE(looks_binary(std::string(7999, 'a') + std::string(1, '\0')));
    EXPECT_FALSE(looks_binary(std::string(8000, 'a') + std::string(1, '\0')));
    EXPECT_FALSE(looks_binary("int main() {}\n"));
    EXPECT_FALSE(looks_binary(""));
    EXPECT_FALSE(looks_binary("caf\xC3\xA9 \xF0\x9F\x98\x80\n")) << "UTF-8 has no NUL";
}

TEST(EngineWorkspaceAudit, OversizedAndBinaryFilesAreSkippedWithAReasonAndCounted) {
    Fixture fx;
    fx.file("a.c", "int a;");
    fx.file("assets/logo.png", binary_bytes);
    fx.file("big.sql", std::string(max_index_bytes + 1, 'b'));
    const Workspace ws = fx.open();

    EXPECT_EQ(ws.files().live_count(), 1U);
    EXPECT_EQ(skipped_paths(ws), (std::vector<std::string>{"assets/logo.png", "big.sql"}));
    EXPECT_EQ(ws.status().skipped_binary, 1U);
    EXPECT_EQ(ws.status().skipped_too_large, 1U);
    EXPECT_EQ(skip_reason(ws.skipped().at("assets/logo.png")),
              "binary (a NUL byte in its first 8000 bytes)");
    EXPECT_EQ(skip_reason(ws.skipped().at("big.sql")), "4.1 MiB is over the 4.0 MiB index limit");
    EXPECT_TRUE(ws.status().problems.empty()) << "a skip is a decision, not an unreadable file";
}

TEST(EngineWorkspaceAudit, ASkipRecordFollowsTheFile) {
    Fixture fx;
    fx.file("a.c", "int a;");
    fx.file("blob.dat", binary_bytes);
    fx.file("gone/blob.dat", binary_bytes);
    Workspace ws = fx.open();
    ASSERT_EQ(ws.status().skipped_binary, 2U);

    // An indexed file that turns binary leaves the table and gains a record.
    fx.file("a.c", binary_bytes);
    fx.kernel.path("a.c");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.c"}));
    EXPECT_FALSE(ws.files().find("a.c"));
    EXPECT_EQ(ws.status().skipped_binary, 3U);

    // A skipped file that becomes text is indexed and its record goes.
    fx.file("blob.dat", "now text\n");
    fx.kernel.path("blob.dat");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"blob.dat"}));
    EXPECT_EQ(skipped_paths(ws), (std::vector<std::string>{"a.c", "gone/blob.dat"}));

    // Deleted, alone or with its directory: no record of a file that is not there.
    fs::remove(fx.dir.path() / "a.c");
    fs::remove_all(fx.dir.path() / "gone");
    fx.kernel.path("a.c");
    fx.kernel.subtree("gone/");
    static_cast<void>(ws.settle());
    EXPECT_TRUE(ws.skipped().empty());
    EXPECT_EQ(ws.status().skipped_binary, 0U);
}

TEST(EngineWorkspaceAudit, ARescanKeepsTheRecordsOfFilesStillThere) {
    Fixture fx;
    fx.file("src/logo.png", binary_bytes);
    fx.file("src/a.c", "int a;");
    Workspace ws = fx.open();
    fx.kernel.subtree("src/");
    static_cast<void>(ws.settle());
    EXPECT_EQ(skipped_paths(ws), (std::vector<std::string>{"src/logo.png"}));
    fx.kernel.overflow();
    static_cast<void>(ws.settle());
    EXPECT_EQ(skipped_paths(ws), (std::vector<std::string>{"src/logo.png"}));
    EXPECT_EQ(ws.files().live_count(), 1U);
}

// The record of a binary is trusted like a table row, by git's racy-clean rule:
// made within the racy window of the file's mtime, an identical stat proves
// nothing. Here the binary becomes same-size text inside one timestamp tick
// and its own event is lost — only the overflow's rescan can find it.
TEST(EngineWorkspaceAudit, ARacySkipRecordIsReadAgainAfterLostEvents) {
    const ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    FakeKernel kernel;
    dir.write("a.dat", binary_bytes);
    ulsp::core::FakeClock clock; // "now": the record is as young as the file
    clock.advance(std::chrono::system_clock::now().time_since_epoch());
    Workspace ws(dir.path(), pool, clock, ulsp::test::fake_watcher(kernel),
                 GitEnv{dir.path() / "no-home", {}});
    ASSERT_EQ(skipped_paths(ws), (std::vector<std::string>{"a.dat"}));

    const auto mtime = fs::last_write_time(dir.path() / "a.dat");
    dir.write("a.dat", std::string(binary_bytes.size(), 't'));
    fs::last_write_time(dir.path() / "a.dat", mtime);
    kernel.overflow();
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.dat"}));
    EXPECT_TRUE(ws.files().find("a.dat"));
    EXPECT_TRUE(ws.skipped().empty());
    EXPECT_EQ(ws.status().skipped_binary, 0U);
}

TEST(EngineWorkspaceAudit, ASkippedFileReplacedByADirectoryLeavesNoRecord) {
    Fixture fx;
    fx.file("thing", binary_bytes);
    fx.file("other/blob", binary_bytes);
    Workspace ws = fx.open();
    ASSERT_EQ(ws.status().skipped_binary, 2U);

    fs::remove(fx.dir.path() / "thing");
    fx.file("thing/a.c", "int a;");
    fx.kernel.path("thing"); // backends that cannot tell a directory from a file
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"thing/a.c"}));
    EXPECT_EQ(skipped_paths(ws), (std::vector<std::string>{"other/blob"}));
    EXPECT_EQ(ws.status().skipped_binary, 1U);

    fs::remove(fx.dir.path() / "other" / "blob");
    fx.file("other/blob/b.c", "int b;");
    fx.kernel.subtree("other/blob/");
    static_cast<void>(ws.settle());
    EXPECT_TRUE(ws.skipped().empty());
    EXPECT_EQ(ws.status().skipped_binary, 0U);
}

// FSEvents reports events it dropped below a directory as a rescan of that
// directory. It is rescanned, and it is not healthy.
TEST(EngineWorkspaceAudit, EventsLostBelowADirectoryAreDegradedNotOnlyRescanned) {
    Fixture fx;
    fx.file("src/a.c", "int a;");
    Workspace ws = fx.open();
    fx.file("src/missed.c", "int missed;");
    fx.kernel.lost_subtree("src/");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"src/missed.c"}));
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::degraded);
    EXPECT_EQ(ws.status().overflows, 1U);
    EXPECT_EQ(ws.status().full_rescans, 1U) << "only the directory named, not the workspace";
    EXPECT_NE(ws.status().degraded_reason.find("lost events under 'src/'"), std::string::npos)
        << ws.status().degraded_reason;
    EXPECT_TRUE(ws.status().degraded_reason.ends_with(Workspace::lost_events_advice()));
#if !defined(__linux__)
    EXPECT_EQ(ws.status().degraded_reason.find("inotify"), std::string::npos)
        << "a Linux sysctl cannot fix this backend";
#endif

    // A directory that merely appeared is an ordinary rescan.
    Fixture healthy;
    Workspace other = healthy.open();
    healthy.file("new/a.c", "int a;");
    healthy.kernel.subtree("new/");
    static_cast<void>(other.settle());
    EXPECT_EQ(other.status().watch, WorkspaceStatus::Watch::ok);
}

TEST(EngineWorkspaceAudit, AnEditorsSwapAndBackupFilesAreNeverIndexed) {
    Fixture fx;
    fx.file("a.c", "int a;");
    fx.file(".a.c.swp", "b0VIM 9.0");
    Workspace ws = fx.open();
    fx.file("a.c~", "int a;");
    fx.file(".#a.c", "user@host.1234");
    fx.file("4913", "");
    for (const char* path : {".a.c.swp", "a.c~", ".#a.c", "4913"}) {
        fx.kernel.path(path);
    }
    EXPECT_TRUE(ws.settle().changed.empty());
    EXPECT_EQ(ws.files().live_count(), 1U);
    EXPECT_TRUE(ws.skipped().empty()) << "ignored, which is not the same as skipped";
}

// The gap: another process creates a file the instant a directory's watch
// starts. Listing first would miss it, and the fake kernel sends no event for
// it — only watch-then-list finds it.
TEST(EngineWorkspaceAudit, ADirectoryIsWatchedBeforeItIsListed) {
    Fixture fx;
    fx.file("src/a.c", "int a;");
    fx.file("src/deep/b.c", "int b;");
    fx.kernel.on_watch = [&](std::string_view dir) {
        fx.dir.write(std::string(dir) + "raced.c", "int raced;");
    };
    Workspace ws = fx.open();
    EXPECT_TRUE(ws.files().find("raced.c"));
    EXPECT_TRUE(ws.files().find("src/raced.c"));
    EXPECT_TRUE(ws.files().find("src/deep/raced.c"));
    EXPECT_EQ(fx.kernel.watched.size(), 3U);

    // A directory that appears later gets the same order.
    fx.kernel.on_watch = [&](std::string_view dir) {
        fx.dir.write(std::string(dir) + "late.c", "int late;");
    };
    fx.file("new/c.c", "int c;");
    fx.kernel.subtree("new/");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"new/c.c", "new/late.c"}));
}

} // namespace
