// The storage of published read models: copy-on-write segmented arrays and
// the append-only string store. The property that matters is sharing — a
// copy shares untouched segments, writes never reach a published version —
// and, for the store, that a reader resolves old ids while the writer appends.
#include "engine/core/cow_array.hpp"
#include "engine/core/string_store.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace ulsp::core {
namespace {

TEST(EngineCowArray, ACopySharesAndAWriteNeverReachesThePublishedVersion) {
    CowArray<std::uint32_t> published;
    for (std::uint32_t i = 0; i < 3 * CowArray<std::uint32_t>::segment_size + 5; ++i) {
        published.push_back(i);
    }
    const CowArray<std::uint32_t>& frozen = published;
    CowArray<std::uint32_t> next = frozen;
    next.set(1, 100);  // clones segment 0 only
    next.push_back(7); // clones the tail segment
    next.mut(1) += 1;  // writes the clone in place now
    EXPECT_EQ(frozen[1], 1U);
    EXPECT_EQ(next[1], 101U);
    EXPECT_EQ(frozen.size() + 1, next.size());
    EXPECT_EQ(&frozen[CowArray<std::uint32_t>::segment_size],
              &next[CowArray<std::uint32_t>::segment_size]); // untouched: shared
    EXPECT_NE(&frozen[0], &next[0]);
    EXPECT_THROW(static_cast<void>(next.at(next.size())), InvariantError);
    EXPECT_THROW(next.resize(1, 0), InvariantError);
}

TEST(EngineCowArray, AdoptAliasesUntilWritten) {
    auto backing = std::make_shared<std::vector<std::uint64_t>>(5000, 9);
    auto array = CowArray<std::uint64_t>::adopt(*backing, backing);
    EXPECT_EQ(array.size(), 5000U);
    EXPECT_EQ(&array[0], backing->data());
    array.set(0, 1);
    EXPECT_EQ((*backing)[0], 9U); // cloned, the backing is untouched
    EXPECT_EQ(array[0], 1U);
    EXPECT_EQ(&array[4999], backing->data() + 4999); // the second segment still aliases
    EXPECT_EQ(array.to_vector().size(), 5000U);
}

TEST(EngineCowArray, AdoptSegmentsAliasesEachStoredSegment) {
    constexpr auto full = CowArray<std::uint32_t>::segment_size;
    auto first = std::make_shared<std::vector<std::uint32_t>>(full, 1);
    auto second = std::make_shared<std::vector<std::uint32_t>>(7, 2);
    const std::vector<std::span<const std::uint32_t>> parts{*first, *second};
    auto keep = std::make_shared<std::pair<decltype(first), decltype(second)>>(first, second);
    auto array = CowArray<std::uint32_t>::adopt_segments(parts, keep);
    EXPECT_EQ(array.size(), full + 7);
    EXPECT_EQ(&array[0], first->data());
    EXPECT_EQ(&array[full], second->data());
    EXPECT_EQ(array[full + 6], 2U);
    array.push_back(3); // appends into a clone of the last segment
    EXPECT_EQ(second->size(), 7U);
    EXPECT_EQ(array[full + 7], 3U);
    EXPECT_EQ(CowArray<std::uint32_t>::adopt_segments({}, keep).size(), 0U);
}

TEST(EngineCowArray, AdoptSegmentsRefusesAShortSegmentBeforeTheLast) {
    std::vector<std::uint32_t> a(10, 1);
    std::vector<std::uint32_t> b(10, 2);
    const std::vector<std::span<const std::uint32_t>> parts{a, b};
    EXPECT_THROW(static_cast<void>(CowArray<std::uint32_t>::adopt_segments(parts, nullptr)),
                 InvariantError);
    std::vector<std::uint32_t> big(CowArray<std::uint32_t>::segment_size + 1, 0);
    const std::vector<std::span<const std::uint32_t>> one{big};
    EXPECT_THROW(static_cast<void>(CowArray<std::uint32_t>::adopt_segments(one, nullptr)),
                 InvariantError);
}

TEST(EngineStringStore, InternsOnceAndAdoptsAZeroCopyTable) {
    StringStore store;
    const auto a = store.intern("alpha");
    EXPECT_EQ(store.intern("alpha"), a);
    const std::string longer(1U << 19U, 'x'); // its own chunk
    const auto b = store.intern(longer);
    EXPECT_EQ(store.str(b), longer);
    EXPECT_EQ(store.str(store.intern("beta")), "beta");
    EXPECT_EQ(store.str(a), "alpha");

    auto blob = std::make_shared<std::string>("onetwo");
    const std::vector<std::uint32_t> offsets{0, 3, 6};
    auto adopted = StringStore::adopt(*blob, offsets, blob);
    EXPECT_EQ(adopted->str(1), "two");
    EXPECT_EQ(adopted->memory_bytes(), StringStore().memory_bytes()) << "read where it is";
    EXPECT_EQ(adopted->find("one"), std::optional<StringStore::Id>(0));
    EXPECT_EQ(adopted->intern("two"), 1U) << "a string of the table has its id there";
    EXPECT_EQ(adopted->find("three"), std::nullopt);
    EXPECT_EQ(adopted->intern("three"), 2U);
    EXPECT_EQ(adopted->intern("three"), 2U);
    EXPECT_EQ(adopted->find("three"), std::optional<StringStore::Id>(2));
    EXPECT_EQ(adopted->find("two"), std::optional<StringStore::Id>(1));
    const std::vector<std::uint32_t> bad{0, 4, 3};
    EXPECT_THROW(static_cast<void>(StringStore::adopt(*blob, bad, blob)), InvariantError);
}

TEST(EngineStringStore, ReadersResolvePublishedIdsWhileTheWriterAppends) {
    StringStore store;
    std::vector<StringStore::Id> ids;
    for (int i = 0; i < 1000; ++i) {
        ids.push_back(store.intern("s" + std::to_string(i)));
    }
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        while (!stop.load(std::memory_order_acquire)) {
            for (int i = 0; i < 1000; i += 97) {
                ASSERT_EQ(store.str(ids[static_cast<std::size_t>(i)]), "s" + std::to_string(i));
            }
        }
    });
    for (int i = 1000; i < 40000; ++i) { // crosses many blocks and chunks
        store.intern("s" + std::to_string(i));
    }
    stop.store(true, std::memory_order_release);
    reader.join();
    EXPECT_EQ(store.size(), 40000U);
}

} // namespace
} // namespace ulsp::core
