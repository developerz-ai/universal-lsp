// What is on disk when a request arrives is in its answer, however long the
// watcher's debounce still has to run (docs/engine/filesystem-changes.md). The
// clock stands still and the watcher is the platform's own: no debounce ever
// elapses here, so whatever an answer holds, the request itself took in.
#include "../core/temp_dir.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;

class FreshAnswersTest : public testing::Test {
protected:
    FreshAnswersTest() {
        test::make_chain_repo(root(), "alpha", 20);
        options_.host.registry = &analysis::parse::LanguageRegistry::builtin();
        options_.host.clock = &clock_;
        options_.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        options_.host.threads = 2;
        options_.host.tick = 5ms;
    }

    fs::path root() const { return scratch_.path() / "repo"; }

    void write_new(int files) const {
        for (int i = 0; i < files; ++i) {
            const std::string n = std::to_string(i);
            test::write_file(root() / ("src/new/n" + n + ".ts"),
                             "export function freshFn" + n + "(): number { return " + n + "; }\n");
        }
    }

    static int found(const indexer::IndexSnapshot& snap, int files) {
        int n = 0;
        for (int i = 0; i < files; ++i) {
            n += indexer::resolve_symbol(snap, "freshFn" + std::to_string(i)).empty() ? 0 : 1;
        }
        return n;
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
    session::RegistryOptions options_;
};

TEST_F(FreshAnswersTest, ARequestRightAfterABurstOfWritesSeesEveryFile) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    for (const int files : {1, 200}) {
        write_new(files);
        fs::remove(root() / "src/d1/alpha_19.ts");
        const auto answer = lease.host().prepare({}, {}, deadline);
        ASSERT_FALSE(answer.timed_out);
        EXPECT_EQ(found(*answer.snapshot, files), files);
        EXPECT_TRUE(indexer::resolve_symbol(*answer.snapshot, "alphaFn19").empty());
        EXPECT_EQ(answer.snapshot->status().pending, 0U);
    }
}

// More than a request integrates in one go: what it asks for is in, and the
// answer counts the rest instead of passing for complete.
TEST_F(FreshAnswersTest, AfterAHugeBurstItSeesWhatItAskedForAndSaysWhatIsLeft) {
    options_.host.integrate_all_below = 16;
    options_.host.slots = nullptr;
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const auto slots = registry.options().host.slots;
    const auto one = slots->try_take(); // the background stays out of it
    const auto two = slots->try_take();
    write_new(100);
    const auto answer = lease.host().prepare({{}, "freshFn73"}, {}, deadline);
    ASSERT_FALSE(answer.timed_out);
    EXPECT_FALSE(indexer::resolve_symbol(*answer.snapshot, "freshFn73").empty());
    EXPECT_GT(answer.snapshot->status().pending, 50U);
    EXPECT_EQ(lease.host().state(), session::HostState::indexing);
}

/// The platform's watcher, with a writer at work whenever the host looks for
/// events: what was written is always reported before the clock is read again.
class WriterAtWork final : public watch::Watcher {
public:
    WriterAtWork(std::unique_ptr<watch::Watcher> native, std::function<void()> write)
        : native_(std::move(native)), write_(std::move(write)) {}

    watch::AddResult add_directory(std::string_view dir) override {
        return native_->add_directory(dir);
    }

    void poll(std::chrono::milliseconds timeout, std::vector<watch::WatchEvent>& out) override {
        write_();
        native_->flush();
        native_->poll(timeout, out);
    }

    void flush() override { native_->flush(); }

private:
    std::unique_ptr<watch::Watcher> native_;
    std::function<void()> write_;
};

class BurstTest : public FreshAnswersTest {
protected:
    static constexpr int rounds = 8;
    static constexpr int files = 49 + rounds;

    BurstTest() {
        options_.host.watcher = [this](const fs::path& opened) {
            return std::make_unique<WriterAtWork>(watch::make_native_watcher(opened),
                                                  [this] { write_a_round(); });
        };
    }

    /// Runs the burst, a write a second, until the host has taken in its last event.
    void burst() {
        round_ = 0;
        ASSERT_TRUE(test::wait_until([&] { return round_.load() > rounds; }));
    }

    std::atomic<int> round_{-1}; // before the burst

private:
    void write_a_round() {
        const int now = round_.load();
        if (now < 0 || now > rounds) {
            return;
        }
        if (now < rounds) {
            clock_.advance(1s);
            write_new(50 + now);
        }
        ++round_; // once more than it writes
    }
};

// A writer still at work while a `settle` runs: what came in after its last files were
// chosen is settled too, or the answer would say "done" beside files it knows changed.
TEST_F(FreshAnswersTest, ASettledAnswerLeavesNoFileItKnowsChanged) {
    std::atomic<int> to_write{0};
    std::atomic<int> written{0};
    options_.host.watcher = [&](const fs::path& opened) {
        return std::make_unique<WriterAtWork>(watch::make_native_watcher(opened), [&] {
            if (written < to_write) {
                write_new(++written);
            }
        });
    };
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    for (const int more : {1, 2, 3, 4, 5}) {
        to_write = written + more;
        const auto answer = lease.host().settle({}, deadline);
        ASSERT_FALSE(answer.timed_out);
        EXPECT_EQ(answer.snapshot->status().pending, 0U) << "after " << more;
        ASSERT_TRUE(test::wait_until([&] { return written == to_write; }));
    }
}

// Nobody asks: nothing is indexed while the burst goes on, then all of it at once.
TEST_F(BurstTest, WithoutARequestItWaitsUntilItIsQuiet) {
    test::write_file(root() / "src/new/old.ts", "export const old = 1;\n"); // watched already
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    const auto before = lease.host().settle({}, deadline).snapshot->status().epoch;
    burst();
    EXPECT_EQ(lease.host().latest()->status().epoch, before);
    EXPECT_EQ(found(*lease.host().latest(), files), 0);
    clock_.advance(3s);
    EXPECT_TRUE(test::wait_until([&] { return found(*lease.host().latest(), files) == files; }));
    EXPECT_EQ(lease.host().latest()->status().epoch, before + 1);
}

// inotify says nothing of files in a directory nobody watches yet: it is quiet one
// period after the directory came, and what is written from then on is a burst too.
TEST_F(BurstTest, InANewDirectoryItIsIndexedInAFewBatchesAndNothingIsMissed) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    const auto before = lease.host().settle({}, deadline).snapshot->status().epoch;
    burst();
    clock_.advance(3s);
    EXPECT_TRUE(test::wait_until([&] { return found(*lease.host().latest(), files) == files; }));
    EXPECT_LT(lease.host().latest()->status().epoch, before + rounds / 2 + 1);
}

} // namespace
