#include "engine/core/cancel.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <stop_token>

namespace {

using ulsp::core::FileGenerations;
using ulsp::core::FileId;
using ulsp::core::Generation;

TEST(EngineCancel, UnknownFileStartsAtGenerationZero) {
    const FileGenerations generations;
    EXPECT_EQ(generations.current(FileId{1}), Generation{0});
}

TEST(EngineCancel, SupersedeStopsInFlightJobsAndMakesThemStale) {
    FileGenerations generations;
    const auto a = generations.begin(FileId{1});
    const auto b = generations.begin(FileId{1});
    EXPECT_TRUE(generations.is_current(a));
    EXPECT_FALSE(a.stop.stop_requested());

    EXPECT_NE(generations.supersede(FileId{1}), a.generation);
    EXPECT_TRUE(a.stop.stop_requested());
    EXPECT_TRUE(b.stop.stop_requested());
    EXPECT_FALSE(generations.is_current(a));
    EXPECT_FALSE(generations.is_current(b));
}

TEST(EngineCancel, StopCallbackSeesTheNewGenerationAndMayQueryTheRegistry) {
    FileGenerations generations;
    const auto job = generations.begin(FileId{1});
    std::optional<Generation> seen;
    // Runs synchronously inside supersede(); calling back into the registry
    // deadlocks if stop is requested under its lock.
    const std::stop_callback on_stop(job.stop, [&] { seen = generations.current(FileId{1}); });
    const Generation next = generations.supersede(FileId{1});
    ASSERT_TRUE(seen.has_value());
    EXPECT_EQ(*seen, next);
    EXPECT_NE(next, job.generation);
}

TEST(EngineCancel, RetireStopsJobsAndDropsTheFile) {
    FileGenerations generations;
    const auto job = generations.begin(FileId{4});
    std::optional<Generation> seen;
    const std::stop_callback on_stop(job.stop, [&] { seen = generations.current(FileId{4}); });
    generations.retire(FileId{4});
    EXPECT_TRUE(job.stop.stop_requested());
    EXPECT_EQ(seen, Generation{}); // already gone when the callback ran
    EXPECT_EQ(generations.tracked(), 0U);
    EXPECT_FALSE(generations.is_current(job));
}

TEST(EngineCancel, ARetiredTicketNeverBecomesCurrentAgain) {
    FileGenerations generations;
    const auto old = generations.begin(FileId{4});
    generations.retire(FileId{4});
    const auto reborn = generations.begin(FileId{4}); // the path reappears
    EXPECT_FALSE(generations.is_current(old));
    EXPECT_TRUE(generations.is_current(reborn));
    EXPECT_NE(reborn.generation, old.generation);
    generations.retire(FileId{99}); // never seen: nothing to do
    EXPECT_EQ(generations.tracked(), 1U);
}

TEST(EngineCancel, NewTicketAfterSupersedeIsFreshAndCurrent) {
    FileGenerations generations;
    const auto first = generations.begin(FileId{1});
    const Generation next = generations.supersede(FileId{1});
    const auto fresh = generations.begin(FileId{1});
    EXPECT_EQ(fresh.generation, next);
    EXPECT_NE(fresh.generation, first.generation);
    EXPECT_FALSE(fresh.stop.stop_requested());
    EXPECT_TRUE(generations.is_current(fresh));
}

TEST(EngineCancel, FilesAreIndependent) {
    FileGenerations generations;
    const auto other = generations.begin(FileId{2});
    generations.supersede(FileId{1});
    EXPECT_FALSE(other.stop.stop_requested());
    EXPECT_TRUE(generations.is_current(other));
}

TEST(EngineCancel, StaleResultIsDroppedEvenIfTheJobIgnoredItsToken) {
    FileGenerations generations;
    const auto job = generations.begin(FileId{9});
    generations.supersede(FileId{9}); // the job never looks at job.stop
    // The committer's check is independent of whether the job stopped.
    EXPECT_FALSE(generations.is_current(job));
}

} // namespace
