// What a loaded workspace does while nothing happens: a tick looks whether something did, and that
// is all of it, whatever became of the directory. Counted in reads of the clock: a tick makes the
// same number each time, and one more when it publishes what the workspace is at.
#include "../core/hold.hpp"
#include "../core/temp_dir.hpp"
#include "../workspace/rescan_watcher.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/clock.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif
#if defined(__linux__)
#include "engine/core/handles.hpp"

#include <sys/inotify.h>

#include <array>
#endif

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;

/// Moves when it is told to, and counts who asks it.
class CountingClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        reads_.fetch_add(1);
        return time_.now();
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return time_.wall_now();
    }

    void advance(std::chrono::nanoseconds by) noexcept { time_.advance(by); }

    std::uint64_t reads() const noexcept { return reads_.load(); }

private:
    core::FakeClock time_;
    mutable std::atomic<std::uint64_t> reads_{0};
};

class Ticks {
public:
    explicit Ticks(CountingClock& clock) : clock_(clock) {}

    void count() {
        {
            const std::scoped_lock lock(mutex_);
            const std::uint64_t reads = clock_.reads();
            const std::uint64_t cost = reads - std::exchange(reads_, reads);
            alike_ = cost == cost_ ? alike_ + 1 : 0;
            cost_ = cost;
            if (asked_) {
                clock_.advance(1h);
            }
        }
        counted_.notify_all();
    }

    /// How often a tick reads the clock, once twenty in a row did it as often. Time goes on with
    /// each: where a change overtakes the index being saved, that is put off, and a tick asks the
    /// clock once more until it is due.
    std::uint64_t cost() {
        std::unique_lock lock(mutex_);
        alike_ = 0;
        asked_ = true;
        EXPECT_TRUE(counted_.wait_for(lock, deadline, [this] { return alike_ >= 20; }));
        asked_ = false;
        return cost_;
    }

private:
    CountingClock& clock_;
    std::mutex mutex_;
    std::condition_variable counted_;
    std::uint64_t reads_ = 0;
    std::uint64_t cost_ = 0;
    int alike_ = 0;
    bool asked_ = false;
};

/// Is asked once a tick what happened.
class TickWatcher final : public watch::Watcher {
public:
    TickWatcher(Ticks& ticks, const std::atomic<std::uint64_t>& looks)
        : ticks_(ticks), rescans_(looks) {}

    watch::AddResult add_directory(std::string_view dir) override {
        return rescans_.add_directory(dir);
    }

    void poll(std::chrono::milliseconds timeout, std::vector<watch::WatchEvent>& out) override {
        ticks_.count();
        rescans_.poll(timeout, out);
    }

private:
    Ticks& ticks_;
    test::RescanWatcher rescans_;
};

class QuietHostTest : public testing::Test {
protected:
    QuietHostTest() { test::make_chain_repo(repo(), "alpha", 20); }

    fs::path repo() const { return scratch_.path() / "a"; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [this](const fs::path&) {
            return std::make_unique<TickWatcher>(ticks_, looks_);
        };
        o.host.threads = 2;
        o.host.tick = 5ms;
        return o;
    }

    /// What a tick costs once the workspace has taken in what is on disk, and saved it.
    std::uint64_t tick_at_rest(const session::Lease& lease) {
        looks_.fetch_add(1);
        EXPECT_FALSE(lease.host().settle({}, deadline).timed_out);
        return ticks_.cost();
    }

    test::TempDir scratch_;
    CountingClock clock_;
    Ticks ticks_{clock_};
    std::atomic<std::uint64_t> looks_ = 0; // raised after a change
};

TEST_F(QuietHostTest, ADirectoryThatIsGoneIsNoNewsAtEachTick) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    const std::uint64_t there = tick_at_rest(lease);
    fs::rename(repo(), scratch_.path() / "b");
    EXPECT_EQ(tick_at_rest(lease), there);
    EXPECT_TRUE(lease.host().status().problem.starts_with("the directory is not there"))
        << lease.host().status().problem;
    fs::rename(scratch_.path() / "b", repo());
    EXPECT_EQ(tick_at_rest(lease), there);
    EXPECT_EQ(lease.host().status().problem, "");
    EXPECT_EQ(lease.host().status().files_done, 21U) << "its files, and package.json";
}

TEST_F(QuietHostTest, ASaveThatAChangeOvertookIsMadeUpFor) {
    test::Hold writing;
    std::atomic<int> saves = 0;
    int made_up = 0;
    session::RegistryOptions held = options();
    held.host.checkpoint_fault = [&](std::string_view step) {
        if (step == "write") {
            writing.pass();
        } else if (step == "cleanup") { // its last
            ++saves;
        }
    };
    {
        session::WorkspaceRegistry registry(held);
        const session::Lease lease = registry.acquire(repo());
        const std::uint64_t there = tick_at_rest(lease);
        writing.close();
        test::write_file(repo() / "new.ts", "export function once(): void {}\n");
        EXPECT_EQ(tick_at_rest(lease), there) << "while it is written";
        ASSERT_TRUE(writing.holds());
        test::write_file(repo() / "new.ts", "export function twice(): void {}\n");
        looks_.fetch_add(1);
        EXPECT_FALSE(lease.host().settle({}, deadline).timed_out);
        made_up = saves + 2; // the one that is held, and one with `twice`
        writing.open();
        EXPECT_TRUE(test::wait_until([&] {
            static_cast<void>(ticks_.cost()); // time goes on
            return saves == made_up;
        }));
        EXPECT_EQ(ticks_.cost(), there);
    }
    EXPECT_EQ(saves, made_up) << "closing it had nothing left to save";

    std::atomic<int> read = 0;
    session::RegistryOptions again = options();
    again.host.extract_fault = [&read](const std::string&) { ++read; };
    session::WorkspaceRegistry registry(again);
    const session::Lease lease = registry.acquire(repo());
    const auto answer = lease.host().settle({}, deadline);
    ASSERT_TRUE(answer.snapshot);
    EXPECT_FALSE(indexer::resolve_symbol(*answer.snapshot, "twice").empty());
    EXPECT_EQ(read, 0) << "files read again: the save did not have them";
}

#if !defined(_WIN32)
TEST_F(QuietHostTest, NorIsOneThatMayNotBeRead) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root may read all of it";
    }
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    const std::uint64_t there = tick_at_rest(lease);
    fs::permissions(repo(), fs::perms::none);
    const std::uint64_t shut = tick_at_rest(lease);
    const std::string problem = lease.host().status().problem;
    fs::permissions(repo(), fs::perms::owner_all);
    EXPECT_EQ(shut, there);
    EXPECT_TRUE(problem.starts_with("this user may not read the directory")) << problem;
}

// It was looked at again every 30 s, in case it could be read by then: a workspace with one never
// came to rest. Time goes on by an hour with each tick here.
TEST_F(QuietHostTest, NorIsWhatMayNotBeReadInIt) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root may read all of it";
    }
    test::write_file(repo() / "shut/till.ts", "export function till(): void {}\n");
    test::write_file(repo() / "alone.ts", "export function alone(): void {}\n");
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    const std::uint64_t there = tick_at_rest(lease);
    fs::permissions(repo() / "shut", fs::perms::none);
    fs::permissions(repo() / "alone.ts", fs::perms::none);
    const std::uint64_t shut = tick_at_rest(lease);
    const std::size_t unreadable = lease.host().status().watch.unreadable;
    fs::permissions(repo() / "shut", fs::perms::owner_all);
    EXPECT_EQ(shut, there);
    EXPECT_GE(unreadable, 1U);
}
#endif

#if defined(__linux__)
// It opened the directory and read what is in it ten times a second, to say whether it is there:
// on a network share, questions to its server for as long as the workspace is loaded.
TEST_F(QuietHostTest, ATickOpensNothingInTheRepository) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    static_cast<void>(tick_at_rest(lease));
    const core::UniqueFd opens(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    ASSERT_TRUE(opens.valid());
    ASSERT_GE(::inotify_add_watch(opens.get(), repo().c_str(), IN_OPEN), 0);
    const auto any = [&opens] {
        std::array<char, 4096> events{};
        return ::read(opens.get(), events.data(), events.size()) > 0;
    };
    static_cast<void>(ticks_.cost()); // twenty of them
    EXPECT_FALSE(any());
    EXPECT_EQ(lease.host().status().problem, "");
    EXPECT_TRUE(any()) << "who asks for the status has it looked at, and that is seen here";
}
#endif

} // namespace
