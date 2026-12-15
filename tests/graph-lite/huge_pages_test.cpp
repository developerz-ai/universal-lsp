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
using graph_lite::internal::huge_range;
using graph_lite::internal::HugeRange;
using graph_lite::internal::kHugeAdviceFrom;
using graph_lite::internal::kLargePage;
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

// What the hint is given for, wherever a range starts and however long it is:
// whole large pages, all of them inside the range, and every one the range
// holds. A hint for nothing, or one a byte past either end, fails here.
TEST(GraphLiteHugePages, TheHintedRangeIsEveryWholeLargePageInsideAndNoMore) {
    const uintptr_t bases[] = {0, kLargePage, 7 * kLargePage, (uintptr_t{1} << 40) + kLargePage};
    const size_t steps[] = {0, 1, 16, 4095, 4096, kLargePage / 2, kLargePage - 1};
    const size_t lengths[] = {
        kHugeAdviceFrom,     kHugeAdviceFrom + 1,  kHugeAdviceFrom + 4096,
        3 * kLargePage - 1,  3 * kLargePage,       3 * kLargePage + 1,
        10 * kLargePage + 5, 64 * kLargePage + 17, kHugeAdviceFrom + kLargePage};
    for (const uintptr_t base : bases)
        for (const size_t step : steps)
            for (const size_t bytes : lengths) {
                const uintptr_t address = base + step;
                const HugeRange range = huge_range(address, bytes);
                SCOPED_TRACE(testing::Message() << "address " << address << " bytes " << bytes);
                ASSERT_GT(range.length, 0u) << "a range this long holds a whole large page";
                EXPECT_EQ((address + range.offset) % kLargePage, 0u);
                EXPECT_EQ(range.length % kLargePage, 0u);
                EXPECT_LE(range.offset + range.length, bytes) << "past the end";
                EXPECT_LT(range.offset, kLargePage) << "a whole page left out in front";
                EXPECT_LT(bytes - range.offset - range.length, kLargePage)
                    << "a whole page left out behind";
            }
    for (const size_t bytes : {size_t{0}, size_t{1}, kLargePage, kHugeAdviceFrom - 1})
        EXPECT_EQ(huge_range(kLargePage + 16, bytes).length, 0u) << "too small: " << bytes;
    static_assert(huge_range(4096, kHugeAdviceFrom).offset == kLargePage - 4096);
    static_assert(huge_range(4096, kHugeAdviceFrom).length == kLargePage);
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
