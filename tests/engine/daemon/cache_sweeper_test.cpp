// The daemon's I/O thread starts the cache sweep, and waits for none.
#include "../core/gate.hpp"
#include "../core/temp_dir.hpp"
#include "../rpc/harness.hpp"
#include "daemon/cache_sweeper.hpp"
#include "engine/cache/sweep.hpp"
#include "no_new_threads.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <utility>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;

/// A sweep asks the time as it begins: held there, it is on a disk that does not answer.
class SweepClock final : public core::Clock {
public:
    explicit SweepClock(std::shared_ptr<test::Gate> gate) : gate_(std::move(gate)) {}

    std::chrono::steady_clock::time_point now() const noexcept override { return clock.now(); }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        gate_->enter();
        return clock.wall_now();
    }

    core::FakeClock clock;

private:
    std::shared_ptr<test::Gate> gate_;
};

TEST(CacheSweeper, ASweepThatHangsIsNotWaitedForNorJoinedByAnother) {
    const test::TempDir scratch;
    const auto disk = std::make_shared<test::Gate>();
    SweepClock clock(disk);
    const core::FakeClock log_clock;
    core::Logger log(test::quiet_log(), log_clock);
    daemon::CacheSweeper sweeper(scratch.path(), 1h, log, clock);
    const test::Opener answers(disk); // on the way out, before the sweeper joins it
    sweeper.sweep_if_due();
    ASSERT_TRUE(disk->holds(1, 30s));
    sweeper.sweep_if_due(); // not due
    clock.clock.advance(cache::sweep_interval);
    auto next_day = std::async(std::launch::async, [&] {
        sweeper.sweep_if_due();
        sweeper.reap();
    });
    EXPECT_EQ(next_day.wait_for(30s), std::future_status::ready) << "the daemon would stand still";
    EXPECT_EQ(disk->held(), 1U);
    disk->open();
    next_day.get();
    sweeper.join();
    sweeper.sweep_if_due();
    sweeper.join();
    EXPECT_EQ(disk->held(), 2U) << "once it is over, the one that was due comes";
}

#if defined(__linux__)
// The daemon asks for its first sweep once it listens, outside any handler: what is
// thrown there ends it.
TEST(CacheSweeper, WithoutAThreadForItTheSweepStaysDue) {
    const test::TempDir scratch;
    const auto disk = std::make_shared<test::Gate>();
    disk->open();
    const SweepClock clock(disk);
    core::Logger log(test::quiet_log(), clock.clock);
    daemon::CacheSweeper sweeper(scratch.path(), 1h, log, clock);
    {
        const test::NoNewThreads at_the_limit;
        if (!at_the_limit.binds()) {
            GTEST_SKIP() << "RLIMIT_NPROC does not bind this user (root)";
        }
        EXPECT_NO_THROW(sweeper.sweep_if_due());
    }
    EXPECT_EQ(disk->held(), 0U);
    sweeper.sweep_if_due();
    sweeper.join();
    EXPECT_EQ(disk->held(), 1U) << "the next session has it swept, not the next day";
}
#endif

} // namespace
