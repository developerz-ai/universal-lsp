#include "engine/core/cancel.hpp"

#include <gtest/gtest.h>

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

    EXPECT_EQ(generations.supersede(FileId{1}), Generation{1});
    EXPECT_TRUE(a.stop.stop_requested());
    EXPECT_TRUE(b.stop.stop_requested());
    EXPECT_FALSE(generations.is_current(a));
    EXPECT_FALSE(generations.is_current(b));
}

TEST(EngineCancel, NewTicketAfterSupersedeIsFreshAndCurrent) {
    FileGenerations generations;
    (void)generations.begin(FileId{1});
    generations.supersede(FileId{1});
    const auto fresh = generations.begin(FileId{1});
    EXPECT_EQ(fresh.generation, Generation{1});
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
