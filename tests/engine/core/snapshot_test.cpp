#include "engine/core/snapshot.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace {

using ulsp::core::Published;

/// Consistent iff every field derives from `version` — a torn read breaks it.
struct Version {
    std::uint64_t version;
    std::vector<std::uint64_t> fields;
};

std::shared_ptr<const Version> make(std::uint64_t v) {
    return std::make_shared<const Version>(Version{v, std::vector<std::uint64_t>(16, v * 3)});
}

TEST(EngineSnapshot, AcquireReturnsTheLastPublished) {
    Published<Version> published(make(1));
    EXPECT_EQ(published.acquire()->version, 1U);
    published.publish(make(2));
    EXPECT_EQ(published.acquire()->version, 2U);
}

TEST(EngineSnapshot, AHeldVersionSurvivesTheNextPublish) {
    Published<Version> published(make(1));
    const auto held = published.acquire();
    published.publish(make(2));
    EXPECT_EQ(held->version, 1U);
    EXPECT_EQ(held->fields.front(), 3U);
}

TEST(EngineSnapshot, NullIsAnInvariantError) {
    Published<Version> published(make(1));
    EXPECT_THROW(published.publish(nullptr), ulsp::core::InvariantError);
    EXPECT_THROW(Published<Version>{nullptr}, ulsp::core::InvariantError);
}

TEST(EngineSnapshot, ReadersSeeConsistentMonotonicVersionsUnderConcurrentPublish) {
    constexpr std::uint64_t versions = 5000;
    Published<Version> published(make(0));
    std::atomic<bool> done{false};
    std::atomic<std::uint64_t> inconsistencies{0};

    std::vector<std::jthread> readers;
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&] {
            std::uint64_t last = 0;
            while (!done.load(std::memory_order_acquire)) {
                const auto snap = published.acquire();
                bool ok = snap->version >= last;
                for (const auto field : snap->fields) {
                    ok = ok && field == snap->version * 3;
                }
                if (!ok) {
                    inconsistencies.fetch_add(1, std::memory_order_relaxed);
                }
                last = snap->version;
            }
        });
    }
    for (std::uint64_t v = 1; v <= versions; ++v) {
        published.publish(make(v));
    }
    done.store(true, std::memory_order_release);
    readers.clear(); // join
    EXPECT_EQ(inconsistencies.load(), 0U);
    EXPECT_EQ(published.acquire()->version, versions);
}

} // namespace
