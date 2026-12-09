// The storage of published read models: copy-on-write segmented arrays and
// the append-only string store. The property that matters is sharing — a
// copy shares untouched segments, writes never reach a published version —
// and, for the store, that a reader resolves old ids while the writer appends.
#include "engine/core/cow_array.hpp"
#include "engine/core/string_store.hpp"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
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

TEST(EngineStringStore, InternsEachOwnedStringOnce) {
    StringStore store;
    const auto a = store.intern("alpha");
    EXPECT_EQ(store.intern("alpha"), a);
    const std::string longer(1U << 19U, 'x'); // its own chunk
    const auto b = store.intern(longer);
    EXPECT_EQ(store.str(b), longer);
    EXPECT_EQ(store.str(store.intern("beta")), "beta");
    EXPECT_EQ(store.str(a), "alpha");
}

struct MappedStrings {
    std::string blob = "onetwo";
    std::array<std::uint32_t, 4> offsets{3, 0, 1, 6};
    std::string lengths =
        PackedScalarColumn::encode(std::array<std::uint64_t, 4>{3, 3, 2, 0}, sizeof(std::uint32_t));

    static std::shared_ptr<StringStore> open(const std::shared_ptr<MappedStrings>& data) {
        return StringStore::adopt(data->blob, data->offsets,
                                  PackedScalarColumn::adopt(data->lengths, sizeof(std::uint32_t)),
                                  data);
    }
};

TEST(EngineStringStore, BorrowsOverlappingSlicesAndKeepsTheirMappingThroughAppend) {
    auto data = std::make_shared<MappedStrings>();
    const auto at = data->blob.data();
    const std::weak_ptr<MappedStrings> owner = data;
    auto adopted = MappedStrings::open(data);
    data.reset();

    EXPECT_EQ(adopted->memory_bytes(), 0U);
    EXPECT_EQ(adopted->str(0), "two");
    EXPECT_EQ(adopted->str(1), "one");
    EXPECT_EQ(adopted->str(2), "ne");
    EXPECT_TRUE(adopted->str(3).empty());
    EXPECT_EQ(static_cast<const void*>(adopted->str(2).data()), static_cast<const void*>(at + 1));
    EXPECT_EQ(adopted->find("one"), std::optional<StringStore::Id>(1));
    EXPECT_EQ(adopted->intern("ne"), 2U);
    EXPECT_EQ(adopted->intern(""), 3U);
    EXPECT_EQ(adopted->intern("three"), 4U);
    EXPECT_EQ(adopted->str(4), "three");
    EXPECT_EQ(static_cast<const void*>(adopted->str(1).data()), static_cast<const void*>(at));
    EXPECT_FALSE(owner.expired());
    adopted.reset();
    EXPECT_TRUE(owner.expired());
}

TEST(EngineStringStore, RejectsMismatchedAndOutOfBoundsSlices) {
    auto data = std::make_shared<MappedStrings>();
    const auto lengths = PackedScalarColumn::adopt(data->lengths, sizeof(std::uint32_t));
    EXPECT_THROW(static_cast<void>(StringStore::adopt(data->blob, {}, lengths, data)),
                 InvariantError);
    EXPECT_THROW(static_cast<void>(StringStore::adopt(data->blob, data->offsets, lengths, {})),
                 InvariantError);

    data->offsets[1] = std::numeric_limits<std::uint32_t>::max();
    EXPECT_THROW(static_cast<void>(MappedStrings::open(data)), InvariantError);
    data->offsets[1] = 5;
    EXPECT_THROW(static_cast<void>(MappedStrings::open(data)), InvariantError);
    data->offsets[1] = 0;
    data->offsets[3] = 7; // an empty slice may start at the end, never beyond it
    EXPECT_THROW(static_cast<void>(MappedStrings::open(data)), InvariantError);
}

TEST(EngineStringStore, ReadersResolveMappedAndPublishedIdsWhileTheWriterAppends) {
    auto mapped = MappedStrings::open(std::make_shared<MappedStrings>());
    auto& store = *mapped;
    std::vector<StringStore::Id> ids;
    for (int i = 0; i < 1000; ++i) {
        ids.push_back(store.intern("s" + std::to_string(i)));
    }
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        while (!stop.load(std::memory_order_acquire)) {
            ASSERT_EQ(store.str(0), "two");
            ASSERT_EQ(store.str(2), "ne");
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
    EXPECT_EQ(store.size(), 40004U);
}

} // namespace
} // namespace ulsp::core
