#include "engine/core/clock.hpp"
#include "engine/core/error.hpp"
#include "engine/watch/debounce.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>

namespace {

using namespace std::chrono_literals;
using ulsp::core::FakeClock;
using ulsp::watch::Batch;
using ulsp::watch::ChangeKind;
using ulsp::watch::DebounceConfig;
using ulsp::watch::Debouncer;
using ulsp::watch::Priority;

constexpr DebounceConfig config{150ms, 1000ms};

TEST(EngineDebounce, BurstOfFiveHundredEventsIsOneBatch) {
    FakeClock clock;
    Debouncer debouncer(config, clock);
    for (int i = 0; i < 500; ++i) {
        debouncer.add("src/f" + std::to_string(i % 50) + ".c", ChangeKind::path,
                      Priority::background);
        clock.advance(100us); // the whole burst spans 50 ms
    }
    EXPECT_FALSE(debouncer.take_due()) << "still inside the quiet period";
    clock.advance(150ms);
    const auto batch = debouncer.take_due();
    ASSERT_TRUE(batch);
    EXPECT_EQ(batch->raw_events, 500U);
    EXPECT_EQ(batch->background.size(), 50U) << "coalesced to one entry per path";
    EXPECT_FALSE(debouncer.pending());
    EXPECT_FALSE(debouncer.take_due()) << "exactly one batch";
}

TEST(EngineDebounce, EachEventResetsTheQuietPeriod) {
    FakeClock clock;
    Debouncer debouncer(config, clock);
    debouncer.add("a", ChangeKind::path, Priority::background);
    for (int i = 0; i < 5; ++i) {
        clock.advance(149ms);
        EXPECT_FALSE(debouncer.take_due()) << "step " << i;
        debouncer.add("a", ChangeKind::path, Priority::background);
    }
    clock.advance(149ms);
    EXPECT_FALSE(debouncer.take_due());
    clock.advance(1ms);
    EXPECT_TRUE(debouncer.take_due());
}

TEST(EngineDebounce, MaxWaitBoundsANeverQuietBurst) {
    FakeClock clock;
    Debouncer debouncer(config, clock);
    const auto first = clock.now();
    debouncer.add("a", ChangeKind::path, Priority::background);
    while (!debouncer.take_due()) {
        clock.advance(100ms); // always inside the quiet period
        debouncer.add("a", ChangeKind::path, Priority::background);
        ASSERT_LE(clock.now() - first, 1000ms) << "max_wait exceeded";
    }
    EXPECT_EQ(clock.now() - first, 1000ms);
}

TEST(EngineDebounce, DueReportsTheEarlierOfQuietAndMaxWait) {
    FakeClock clock;
    Debouncer debouncer(config, clock);
    EXPECT_FALSE(debouncer.due());
    const auto t0 = clock.now();
    debouncer.add("a", ChangeKind::path, Priority::background);
    EXPECT_EQ(*debouncer.due(), t0 + 150ms);
    clock.advance(900ms);
    debouncer.add("a", ChangeKind::path, Priority::background);
    EXPECT_EQ(*debouncer.due(), t0 + 1000ms);
}

TEST(EngineDebounce, PrioritySplitAndInteractiveWins) {
    FakeClock clock;
    Debouncer debouncer(config, clock);
    debouncer.add("open.c", ChangeKind::path, Priority::background);
    debouncer.add("open.c", ChangeKind::path, Priority::interactive);
    debouncer.add("open.c", ChangeKind::path, Priority::background);
    debouncer.add("other.c", ChangeKind::path, Priority::background);
    const Batch batch = *debouncer.flush();
    EXPECT_EQ(batch.interactive, (std::vector<std::string>{"open.c"}));
    EXPECT_EQ(batch.background, (std::vector<std::string>{"other.c"}));
}

TEST(EngineDebounce, SubtreesSwallowWhatIsUnderThem) {
    FakeClock clock;
    Debouncer debouncer(config, clock);
    debouncer.add("a/b/", ChangeKind::subtree, Priority::background);
    debouncer.add("a/", ChangeKind::subtree, Priority::background);
    debouncer.add("a/b/x.c", ChangeKind::path, Priority::interactive);
    debouncer.add("ab.c", ChangeKind::path, Priority::background);
    debouncer.add("c/", ChangeKind::subtree, Priority::background);
    const Batch batch = *debouncer.flush();
    EXPECT_EQ(batch.subtrees, (std::vector<std::string>{"a/", "c/"}));
    EXPECT_TRUE(batch.interactive.empty());
    EXPECT_EQ(batch.background, (std::vector<std::string>{"ab.c"}));

    debouncer.add("", ChangeKind::subtree, Priority::background);
    debouncer.add("x/", ChangeKind::subtree, Priority::background);
    debouncer.add("y.c", ChangeKind::path, Priority::background);
    const Batch all = *debouncer.flush();
    EXPECT_EQ(all.subtrees, (std::vector<std::string>{""}));
    EXPECT_TRUE(all.background.empty());
}

TEST(EngineDebounce, FlushIgnoresTimeAndEmptyIsNothing) {
    FakeClock clock;
    Debouncer debouncer(config, clock);
    EXPECT_FALSE(debouncer.flush());
    debouncer.add("a", ChangeKind::path, Priority::background);
    EXPECT_TRUE(debouncer.flush());
    EXPECT_FALSE(debouncer.pending());
}

TEST(EngineDebounce, InvalidWindowsAreConfigErrors) {
    FakeClock clock;
    EXPECT_THROW(Debouncer(DebounceConfig{0ms, 10ms}, clock), ulsp::core::ConfigError);
    EXPECT_THROW(Debouncer(DebounceConfig{100ms, 10ms}, clock), ulsp::core::ConfigError);
}

} // namespace
