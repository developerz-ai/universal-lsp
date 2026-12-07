#include "engine/core/error.hpp"
#include "engine/workspace/settle.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using ulsp::workspace::Epoch;
using ulsp::workspace::EpochLog;

TEST(EngineEpochLog, EmptyCommitsDoNotAdvance) {
    EpochLog log;
    EXPECT_EQ(log.current(), Epoch(0));
    EXPECT_EQ(log.commit({}), Epoch(0));
    EXPECT_EQ(log.commit({"a"}), Epoch(1));
    EXPECT_EQ(log.commit({}), Epoch(1));
}

TEST(EngineEpochLog, ChangedSinceIsTheSortedUnionOfLaterEpochs) {
    EpochLog log;
    static_cast<void>(log.commit({"b", "a"}));
    static_cast<void>(log.commit({"c", "a"}));
    static_cast<void>(log.commit({"d"}));
    const auto all = log.since(Epoch(0));
    EXPECT_EQ(all.epoch, Epoch(3));
    EXPECT_EQ(all.changed, (std::vector<std::string>{"a", "b", "c", "d"}));
    EXPECT_TRUE(all.complete);
    EXPECT_EQ(log.since(Epoch(2)).changed, (std::vector<std::string>{"d"}));
    EXPECT_TRUE(log.since(Epoch(3)).changed.empty());
}

TEST(EngineEpochLog, EpochOlderThanTheLogIsIncomplete) {
    EpochLog log;
    for (std::size_t i = 0; i < EpochLog::retained + 5; ++i) {
        static_cast<void>(log.commit({"f" + std::to_string(i)}));
    }
    EXPECT_FALSE(log.since(Epoch(0)).complete);
    EXPECT_TRUE(log.since(Epoch(5)).complete);
    EXPECT_EQ(log.since(Epoch(5)).changed.size(), EpochLog::retained);
}

TEST(EngineEpochLog, FutureEpochIsAProtocolError) {
    EpochLog log;
    EXPECT_THROW(static_cast<void>(log.since(Epoch(1))), ulsp::core::ProtocolError);
}

} // namespace
