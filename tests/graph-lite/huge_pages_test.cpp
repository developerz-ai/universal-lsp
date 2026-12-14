// The large-page hint (src/huge_pages.hpp) is advice and nothing more: whatever
// the system answers, every byte reads as it would have without it, and a hint
// never reaches past the range it was given. Sizes straddle the point where the
// hint starts, and ranges start and end off any page boundary.
#include "huge_pages.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace {

using graph_lite::internal::advise_huge;
using graph_lite::internal::assign_huge;
using graph_lite::internal::kHugeAdviceFrom;
using graph_lite::internal::reserve_huge;
using graph_lite::internal::resize_huge;

// Element counts on both sides of the first hinted size, and well past it.
const size_t kCounts[] = {0,
                          1,
                          1000,
                          kHugeAdviceFrom / sizeof(uint32_t) - 1,
                          kHugeAdviceFrom / sizeof(uint32_t),
                          kHugeAdviceFrom / sizeof(uint32_t) + 4097,
                          3 * kHugeAdviceFrom / sizeof(uint32_t) + 5};

TEST(GraphLiteHugePages, ReservedRoomFillsAndReadsLikeAnyOther) {
    for (const size_t count : kCounts) {
        std::vector<uint32_t> values;
        reserve_huge(values, count);
        EXPECT_GE(values.capacity(), count);
        EXPECT_TRUE(values.empty());
        for (size_t i = 0; i < count; ++i)
            values.push_back(static_cast<uint32_t>(i * 2654435761U));
        for (size_t i = 0; i < count; ++i)
            ASSERT_EQ(values[i], static_cast<uint32_t>(i * 2654435761U)) << count << " at " << i;
    }
}

TEST(GraphLiteHugePages, ResizeAndAssignGiveTheValuesTheVectorWould) {
    for (const size_t count : kCounts) {
        std::vector<uint64_t> zeroed;
        resize_huge(zeroed, count);
        EXPECT_EQ(zeroed, std::vector<uint64_t>(count));
        std::vector<uint8_t> filled;
        assign_huge(filled, count, uint8_t{0xA5});
        EXPECT_EQ(filled, std::vector<uint8_t>(count, 0xA5));
    }
}

TEST(GraphLiteHugePages, GrowingKeepsWhatWasThereAndNeverShrinks) {
    std::vector<uint32_t> values(1000);
    std::iota(values.begin(), values.end(), 7U);
    const std::vector<uint32_t> before = values;
    reserve_huge(values, 2 * kHugeAdviceFrom / sizeof(uint32_t));
    EXPECT_EQ(values, before);
    const size_t room = values.capacity();
    reserve_huge(values, 10); // less than it holds: nothing to do
    EXPECT_EQ(values.capacity(), room);
    EXPECT_EQ(values, before);
}

// A hint over the middle of written memory: bytes inside and around the range
// are untouched, wherever it starts and ends.
TEST(GraphLiteHugePages, AHintOverWrittenBytesChangesNone) {
    const size_t bytes = 3 * kHugeAdviceFrom;
    std::vector<uint8_t> buffer(bytes);
    for (size_t i = 0; i < bytes; ++i)
        buffer[i] = static_cast<uint8_t>(i * 31 + (i >> 12));
    const std::vector<uint8_t> before = buffer;
    for (const size_t start : {size_t{0}, size_t{1}, size_t{4095}, size_t{4097}, bytes / 3})
        for (const size_t length :
             {size_t{0}, size_t{1}, kHugeAdviceFrom - 1, kHugeAdviceFrom, bytes - start}) {
            advise_huge(buffer.data() + start, length);
            ASSERT_EQ(buffer, before) << "start " << start << " length " << length;
        }
    advise_huge(nullptr, 0);
    advise_huge(nullptr, bytes); // no range: nothing to hint
}

} // namespace
