// An answer the deadline cut short says what it does not hold: how many files
// changed on disk since, which ones, and what the host was doing when time ran
// out. "pending 0 files" beside old content reads as "current" (docs/engine/mcp.md,
// "Tool results"). And what reads or writes the whole index keeps no answer waiting:
// a checkpoint, going live. The host is held where each case needs it, never slept on.
#include "../core/hold.hpp"
#include "../core/temp_dir.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;
/// Long enough for a host that is not held; a held one always overruns it.
constexpr auto soon = 300ms;

/// The platform's watcher, which holds the host thread at a poll while asked to.
class HeldWatcher final : public watch::Watcher {
public:
    HeldWatcher(std::unique_ptr<watch::Watcher> native, test::Hold& hold)
        : native_(std::move(native)), hold_(hold) {}

    watch::AddResult add_directory(std::string_view dir) override {
        return native_->add_directory(dir);
    }

    void poll(std::chrono::milliseconds timeout, std::vector<watch::WatchEvent>& out) override {
        hold_.pass();
        native_->poll(timeout, out);
    }

    void flush() override { native_->flush(); }

private:
    std::unique_ptr<watch::Watcher> native_;
    test::Hold& hold_;
};

class StaleAnswersTest : public testing::Test {
protected:
    StaleAnswersTest() {
        test::make_chain_repo(root(), "alpha", 20);
        options_.host.registry = &analysis::parse::LanguageRegistry::builtin();
        options_.host.clock = &clock_;
        options_.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        options_.host.threads = 2;
        options_.host.tick = 5ms;
        options_.host.extract_fault = [this](const std::string&) { extracting_.pass(); };
        options_.host.watcher = [this](const fs::path& opened) {
            return std::make_unique<HeldWatcher>(watch::make_native_watcher(opened), polling_);
        };
    }

    fs::path root() const { return scratch_.path() / "repo"; }

    static bool finds(const session::Answerable& answer, const std::string& name) {
        return !indexer::resolve_symbol(*answer.snapshot, name).empty();
    }

    /// What `ask` gets while the host is held at extracting. On a busy machine its time
    /// may be up before the host is there: then it asks again.
    session::Answerable cut_while_extracting(const std::function<session::Answerable()>& ask) {
        auto cut = ask();
        EXPECT_TRUE(extracting_.holds());
        return cut.snapshot && cut.snapshot->status().pending != 0 ? cut : ask();
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
    session::RegistryOptions options_;
    test::Hold extracting_;
    test::Hold polling_;
};

TEST_F(StaleAnswersTest, ASettleCutWhileItIntegratesCountsAndNamesWhatIsNotIn) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    extracting_.close();
    test::write_file(root() / "src/new.ts", "export function freshOne(): void {}\n");
    const auto cut = cut_while_extracting([&] { return lease.host().settle({}, soon); });
    ASSERT_TRUE(cut.timed_out);
    ASSERT_TRUE(cut.snapshot);
    EXPECT_FALSE(finds(cut, "freshOne"));
    EXPECT_EQ(cut.snapshot->status().pending, 1U) << "the old content, and it says so";
    EXPECT_EQ(cut.backlog.files, std::vector<std::string>{"src/new.ts"});
    EXPECT_EQ(cut.backlog.doing, "indexing 1 file");
    EXPECT_EQ(lease.host().status().files_pending, 1U);
    extracting_.open();
    const auto done = lease.host().settle({}, deadline);
    ASSERT_FALSE(done.timed_out);
    EXPECT_TRUE(finds(done, "freshOne"));
    EXPECT_EQ(done.snapshot->status().pending, 0U);
    EXPECT_TRUE(done.backlog.files.empty());
    EXPECT_EQ(done.backlog.doing, "");
}

TEST_F(StaleAnswersTest, ARequestCutWhileItIntegratesSaysTheSame) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    extracting_.close();
    test::write_file(root() / "src/new.ts", "export function freshOne(): void {}\n");
    const auto cut =
        cut_while_extracting([&] { return lease.host().prepare({{}, "freshOne"}, {}, soon); });
    ASSERT_TRUE(cut.timed_out);
    EXPECT_EQ(cut.snapshot->status().pending, 1U);
    EXPECT_EQ(cut.backlog.files, std::vector<std::string>{"src/new.ts"});
    extracting_.open();
}

// The host never got to the disk for this request: nobody knows yet how many
// files changed, so the count it had before is no answer.
TEST_F(StaleAnswersTest, ARequestCutBeforeTheDiskWasReadDoesNotPassForReconciled) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    polling_.close();
    ASSERT_TRUE(polling_.holds());
    test::write_file(root() / "src/new.ts", "export function freshOne(): void {}\n");
    for (const auto& cut : {lease.host().settle({}, soon), lease.host().prepare({}, {}, soon)}) {
        ASSERT_TRUE(cut.timed_out);
        ASSERT_TRUE(cut.snapshot);
        EXPECT_FALSE(finds(cut, "freshOne"));
        EXPECT_FALSE(cut.snapshot->status().reconciled);
        EXPECT_EQ(cut.backlog.doing, "reading what changed on disk");
    }
    polling_.open();
    const auto done = lease.host().settle({}, deadline);
    EXPECT_TRUE(finds(done, "freshOne"));
    EXPECT_TRUE(done.snapshot->status().reconciled);
}

// Diagnostics published from a cut answer are looked at again then, though no file changed.
TEST_F(StaleAnswersTest, WhoAsksToHearOfACompleteIndexHearsAfterACutToo) {
    std::atomic<int> told{0};
    const auto listener =
        std::make_shared<const session::WorkspaceHost::Listener>([&told] { told.fetch_add(1); });
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    lease.host().when_complete(listener);
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    EXPECT_EQ(told.load(), 1);
    ASSERT_FALSE(lease.host().prepare({}, {}, deadline).timed_out);
    EXPECT_EQ(told.load(), 1) << "it was complete all along";
    polling_.close();
    ASSERT_TRUE(polling_.holds());
    ASSERT_TRUE(lease.host().prepare({}, {}, soon).timed_out);
    EXPECT_EQ(told.load(), 1);
    polling_.open();
    EXPECT_TRUE(test::wait_until([&] { return told.load() == 2; }));
}

TEST_F(StaleAnswersTest, ALongBacklogIsCountedWholeAndNamedInPart) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    extracting_.close();
    for (int i = 10; i < 40; ++i) {
        test::write_file(root() / ("src/new/n" + std::to_string(i) + ".ts"),
                         "export const n" + std::to_string(i) + " = 1;\n");
    }
    const auto cut = cut_while_extracting([&] { return lease.host().settle({}, soon); });
    ASSERT_TRUE(cut.timed_out);
    EXPECT_EQ(cut.snapshot->status().pending, 30U);
    ASSERT_EQ(cut.backlog.files.size(), session::Backlog::listed);
    EXPECT_EQ(cut.backlog.files.front(), "src/new/n10.ts");
    EXPECT_EQ(cut.backlog.doing, "indexing 30 files");
    extracting_.open();
}

TEST_F(StaleAnswersTest, ACheckpointBeingWrittenKeepsNoSettleWaiting) {
    test::Hold writing;
    options_.host.checkpoint_fault = [&writing](std::string_view step) {
        if (step == "write") {
            writing.pass();
        }
    };
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    writing.close();
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    ASSERT_TRUE(writing.holds()) << "the first complete index is saved at once";
    for (const std::string name : {"savedOnce", "savedTwice"}) {
        test::write_file(root() / "src/new.ts", "export function " + name + "(): void {}\n");
        const auto answer = lease.host().settle({}, deadline);
        ASSERT_FALSE(answer.timed_out) << name << ": waited for the checkpoint";
        EXPECT_TRUE(finds(answer, name));
    }
    writing.open();
}

// A restarted host prepares the saved resolutions before any edit and serves the
// unchanged workspace without extracting it again or materializing the graph.
TEST_F(StaleAnswersTest, ALoadedWorkspaceRestoresBeforeAnythingChanged) {
    {
        session::WorkspaceRegistry registry(options_);
        const session::Lease lease = registry.acquire(root());
        ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    }
    const fs::path file = scratch_.path() / "daemon.log";
    core::Logger log(core::LogConfig{.file = file}, clock_);
    options_.host.log = &log;
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    const auto answer = lease.host().prepare({}, {}, deadline);
    ASSERT_FALSE(answer.timed_out);
    ASSERT_TRUE(answer.snapshot);
    EXPECT_TRUE(finds(answer, "alphaFn19"));
    EXPECT_EQ(answer.snapshot->status().pending, 0U);
    const auto restored = [&file] {
        std::ifstream in(file);
        const std::string all(std::istreambuf_iterator<char>(in), {});
        return all.find("index prepare: restored=true materialized=false files_resolved=0 "
                        "files_republished=0 ") != std::string::npos;
    };
    EXPECT_TRUE(test::wait_until(restored, deadline));
}

} // namespace
