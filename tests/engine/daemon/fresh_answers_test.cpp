// What is on disk when a request arrives is in its answer, however long the
// watcher's debounce still has to run (docs/engine/filesystem-changes.md). The
// clock stands still and the watcher is the platform's own: no debounce ever
// elapses here, so whatever an answer holds, the request itself took in.
#include "../core/hold.hpp"
#include "../core/temp_dir.hpp"
#include "../workspace/saved_files.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <string_view>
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

// Nobody asks for it: the host does it while it has nothing else to do.
TEST_F(FreshAnswersTest, FilesSavedAMomentAgoAreProvenInTheBackground) {
    test::WallClock wall;
    options_.host.clock = &wall;
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    const auto settled = lease.host().settle({}, deadline);
    ASSERT_FALSE(settled.timed_out);
    const auto unproven = [&] {
        const auto status = lease.host().latest()->status();
        return status.signatures ? std::ranges::count(*status.signatures, 0U) : -1;
    };
    ASSERT_GE(unproven(), 20);
    wall.pass(1min);
    EXPECT_TRUE(test::wait_until([&] { return unproven() == 0; })) << unproven();
    EXPECT_EQ(lease.host().latest()->status().epoch, settled.snapshot->status().epoch);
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

// The settings are on disk as the files are: what ulsp.toml asks for holds from the next
// answer on, `settle` or not.
TEST_F(FreshAnswersTest, SettingsWrittenJustBeforeHoldForTheAnswer) {
    test::write_file(root() / "notes.txt", "export function noteFn(): number { return 1; }\n");
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    const auto before = lease.host().settle({}, deadline);
    ASSERT_FALSE(before.timed_out);
    EXPECT_TRUE(indexer::resolve_symbol(*before.snapshot, "noteFn").empty());

    test::write_file(root() / "ulsp.toml",
                     "[index]\nexclude = [\"src/d1/\"]\n[languages]\n\"*.txt\" = \"typescript\"\n");
    const auto settled = lease.host().settle({}, deadline);
    ASSERT_FALSE(settled.timed_out);
    EXPECT_FALSE(indexer::resolve_symbol(*settled.snapshot, "noteFn").empty());
    EXPECT_FALSE(indexer::resolve_symbol(*settled.snapshot, "alphaFn3").empty());
    EXPECT_TRUE(indexer::resolve_symbol(*settled.snapshot, "alphaFn13").empty());

    fs::remove(root() / "ulsp.toml");
    const auto asked = lease.host().prepare({}, {}, deadline);
    ASSERT_FALSE(asked.timed_out);
    EXPECT_TRUE(indexer::resolve_symbol(*asked.snapshot, "noteFn").empty());
    EXPECT_FALSE(indexer::resolve_symbol(*asked.snapshot, "alphaFn13").empty());
}

// A typo in it takes no answer away, but `settle` does not pass for done: what was written
// is not in force.
TEST_F(FreshAnswersTest, SettingsThatCannotHoldAreNotSettled) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    write_new(1);
    test::write_file(root() / "ulsp.toml", "[index]\nexclud = [\"src/d1/\"]\n");
    try {
        (void)lease.host().settle({}, deadline);
        ADD_FAILURE() << "settled";
    } catch (const core::ConfigError& e) {
        EXPECT_NE(e.problem().find("exclud"), std::string::npos) << e.problem();
        EXPECT_FALSE(e.fix().empty());
    }
    EXPECT_NE(lease.host().status().problem.find("exclud"), std::string::npos)
        << lease.host().status().problem;
    const auto asked = lease.host().prepare({}, {}, deadline);
    EXPECT_EQ(found(*asked.snapshot, 1), 1);
    EXPECT_FALSE(indexer::resolve_symbol(*asked.snapshot, "alphaFn13").empty());

    test::write_file(root() / "ulsp.toml", "[index]\nexclude = [\"src/d1/\"]\n");
    const auto mended = lease.host().settle({}, deadline);
    ASSERT_FALSE(mended.timed_out);
    EXPECT_TRUE(indexer::resolve_symbol(*mended.snapshot, "alphaFn13").empty());
    EXPECT_EQ(lease.host().status().problem, "");
}

/// The platform's watcher with room for `room` directories, as with fs.inotify.max_user_watches
/// used up: a change in any other is no event. `look` is passed before a directory is listed.
class CrampedWatcher final : public watch::Watcher {
public:
    CrampedWatcher(std::unique_ptr<watch::Watcher> native, std::size_t room,
                   std::shared_ptr<test::Hold> look)
        : native_(std::move(native)), room_(room), look_(std::move(look)) {}

    watch::AddResult add_directory(std::string_view dir) override {
        look_->pass();
        if (!watched_.contains(dir) && watched_.size() >= room_) {
            return watch::AddResult::limit_reached;
        }
        watched_.emplace(dir);
        return native_->add_directory(dir);
    }

    void poll(std::chrono::milliseconds timeout, std::vector<watch::WatchEvent>& out) override {
        std::vector<watch::WatchEvent> all; // FSEvents and Windows watch the whole tree
        native_->poll(timeout, all);
        std::ranges::copy_if(all, std::back_inserter(out), [this](const watch::WatchEvent& event) {
            const auto end = event.path.empty() ? std::string::npos
                                                : event.path.rfind('/', event.path.size() - 2);
            return watched_.contains(end == std::string::npos ? std::string()
                                                              : event.path.substr(0, end + 1));
        });
    }

    void flush() override { native_->flush(); }

private:
    std::unique_ptr<watch::Watcher> native_;
    std::size_t room_;
    std::shared_ptr<test::Hold> look_;
    std::set<std::string, std::less<>> watched_;
};

/// A workspace of four directories, of which the root alone has a watch.
class CrampedTest : public FreshAnswersTest {
protected:
    CrampedTest() {
        options_.host.watcher = [look = look_](const fs::path& opened) {
            return std::make_unique<CrampedWatcher>(watch::make_native_watcher(opened), 1, look);
        };
    }

    std::shared_ptr<test::Hold> look_ = std::make_shared<test::Hold>();
};

TEST_F(CrampedTest, ASettleLooksWhereThereIsNoWatch) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    ASSERT_TRUE(lease.host().status().watch.degraded);
    write_new(3);
    fs::remove(root() / "src/d1/alpha_19.ts");
    const auto answer = lease.host().settle({}, deadline);
    ASSERT_FALSE(answer.timed_out);
    EXPECT_EQ(found(*answer.snapshot, 3), 3);
    EXPECT_TRUE(indexer::resolve_symbol(*answer.snapshot, "alphaFn19").empty());
}

TEST_F(CrampedTest, ASettleThatHasNoTimeToLookSaysSo) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    write_new(1);
    look_->close();
    auto asked = std::async(std::launch::async, [&] { return lease.host().settle({}, 2s); });
    EXPECT_TRUE(look_->holds());
    const auto cut = asked.get();
    look_->open();
    ASSERT_TRUE(cut.timed_out);
    EXPECT_FALSE(cut.snapshot->status().reconciled);
    EXPECT_EQ(cut.backlog.doing, "looking at 3 directories without a watch (the watch limit is "
                                 "reached; `status` says how to raise it)");
    EXPECT_EQ(found(*lease.host().settle({}, deadline).snapshot, 1), 1);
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
