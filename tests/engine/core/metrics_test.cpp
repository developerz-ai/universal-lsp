#include "engine/core/error.hpp"
#include "engine/core/metrics.hpp"

#include <gtest/gtest.h>

#include <thread>
#include <vector>

namespace {

using ulsp::core::Metrics;

TEST(EngineMetrics, CountsAreReadBackByName) {
    Metrics metrics({"files_indexed", "requests"});
    metrics.add(metrics.counter("files_indexed"), 3);
    metrics.add(metrics.counter("requests"));
    EXPECT_EQ(metrics.read(metrics.counter("files_indexed")), 3U);
    const auto snapshot = metrics.snapshot();
    ASSERT_EQ(snapshot.size(), 2U);
    EXPECT_EQ(snapshot[0], (std::pair<std::string, std::uint64_t>{"files_indexed", 3}));
    EXPECT_EQ(snapshot[1], (std::pair<std::string, std::uint64_t>{"requests", 1}));
}

TEST(EngineMetrics, ManyCountersSpanSeveralCacheLines) {
    std::vector<std::string> names;
    for (int i = 0; i < 20; ++i) {
        names.push_back("c" + std::to_string(i));
    }
    Metrics metrics(names);
    for (std::uint32_t i = 0; i < 20; ++i) {
        metrics.add(ulsp::core::CounterId{i}, i);
    }
    for (std::uint32_t i = 0; i < 20; ++i) {
        EXPECT_EQ(metrics.read(ulsp::core::CounterId{i}), i);
    }
}

TEST(EngineMetrics, UnknownOrDuplicateNamesAreInvariantErrors) {
    const Metrics metrics({"a"});
    EXPECT_THROW((void)metrics.counter("b"), ulsp::core::InvariantError);
    EXPECT_THROW(Metrics({"a", "a"}), ulsp::core::InvariantError);
}

TEST(EngineMetrics, UndeclaredCounterIdIsAnInvariantErrorNotAStrayRead) {
    // One counter: ids 1..7 land in the same cache line, 8 in the next stripe,
    // and on the last stripe past the allocation.
    Metrics metrics({"only"});
    for (const std::uint32_t id : {1U, 7U, 8U, 1'000U}) {
        EXPECT_THROW((void)metrics.read(ulsp::core::CounterId{id}), ulsp::core::InvariantError)
            << id;
        EXPECT_THROW(metrics.add(ulsp::core::CounterId{id}), ulsp::core::InvariantError) << id;
    }
    EXPECT_EQ(metrics.read(metrics.counter("only")), 0U);
}

TEST(EngineMetrics, PerThreadIncrementsMergeExactlyOnRead) {
    Metrics metrics({"hits"});
    const auto hits = metrics.counter("hits");
    constexpr int threads = 8;
    constexpr int per_thread = 20'000;
    {
        std::vector<std::jthread> workers;
        for (int t = 0; t < threads; ++t) {
            workers.emplace_back([&] {
                for (int i = 0; i < per_thread; ++i) {
                    metrics.add(hits);
                }
            });
        }
    }
    EXPECT_EQ(metrics.read(hits), std::uint64_t{threads} * per_thread);
}

} // namespace
