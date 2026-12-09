#include "engine/core/cow_array.hpp"
#include "engine/core/packed_scalar_column.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

namespace ulsp::core {
namespace {

TEST(PackedScalarColumn, PreservesMixedBlocksAndTheLastPartialBlock) {
    std::vector<std::uint64_t> values;
    const auto max = std::numeric_limits<std::uint64_t>::max();
    for (std::uint64_t i = 0; i < 128; ++i) {
        values.push_back(max - 62 + i);
    }
    for (std::uint64_t i = 0; i < 128; ++i) {
        values.push_back(i % 39 == 0 ? max - i : std::uint64_t{5});
    }
    for (std::uint64_t i = 0; i < 141; ++i) {
        values.push_back(i * 0x9e3779b97f4a7c15ULL);
    }
    const auto bytes = PackedScalarColumn::encode(values, 8);
    EXPECT_LT(bytes.size(), values.size() * sizeof(std::uint64_t));
    const auto column = PackedScalarColumn::adopt(bytes, 8);
    ASSERT_EQ(column.size(), values.size());
    for (std::size_t i = column.size(); i > 0; --i) {
        EXPECT_EQ(column[i - 1], values[i - 1]) << i - 1;
    }
    std::vector<std::uint64_t> copied(values.size());
    column.copy_to(std::as_writable_bytes(std::span(copied)));
    EXPECT_EQ(copied, values);
    EXPECT_THROW(column.copy_to({}), InvariantError);
}

TEST(PackedScalarColumn, AdoptsEmptyAndNarrowColumns) {
    const auto empty = PackedScalarColumn::encode({}, 1);
    EXPECT_EQ(PackedScalarColumn::adopt(empty, 1).size(), 0U);
    const std::vector<std::uint64_t> bytes{0, 255, 0, 255};
    const auto encoded = PackedScalarColumn::encode(bytes, 1);
    const auto narrow = PackedScalarColumn::adopt(encoded, 1);
    EXPECT_EQ(narrow[1], 255U);
    EXPECT_EQ(narrow[2], 0U);
    EXPECT_THROW(PackedScalarColumn::adopt(encoded, 4), InvariantError);
}

TEST(PackedScalarColumn, ReadsValuesWhichSpanMachineWords) {
    std::vector<std::uint64_t> values;
    for (std::uint64_t i = 0; i < 128; ++i) {
        values.push_back((i * 0x9e3779b97f4a7c15ULL) & ((std::uint64_t{1} << 59) - 1));
    }
    const auto bytes = PackedScalarColumn::encode(values, 8);
    EXPECT_LT(bytes.size(), values.size() * sizeof(std::uint64_t));
    const auto column = PackedScalarColumn::adopt(bytes, 8);
    for (std::size_t i = 0; i < values.size(); ++i) {
        EXPECT_EQ(column[i], values[i]) << i;
    }
}

TEST(PackedScalarColumn, RejectsTruncatedColumnsBeforeUse) {
    const auto encoded = PackedScalarColumn::encode(std::vector<std::uint64_t>(132, 17), 4);
    const std::string_view bytes(encoded);
    for (std::size_t size = 0; size < bytes.size(); ++size) {
        EXPECT_THROW(PackedScalarColumn::adopt(bytes.substr(0, size), 4), InvariantError) << size;
    }
}

TEST(EngineCowArray, PackedSegmentsStayMappedAcrossCopiesAndCloneOnWrite) {
    constexpr auto size = PackedCowArray<std::uint32_t>::segment_size;
    std::vector<std::uint64_t> constant(size, 72);
    const auto bytes = std::make_shared<const std::string>(PackedScalarColumn::encode(constant, 4));
    const auto encoded = PackedScalarColumn::adopt(*bytes, 4);
    const std::array packed{encoded, encoded};
    EXPECT_THROW(PackedCowArray<std::uint64_t>::adopt_packed_segments(packed, bytes),
                 InvariantError);
    const auto old = PackedCowArray<std::uint32_t>::adopt_packed_segments(packed, bytes);
    auto next = old;
    next.set(size - 1, 13);
    next.push_back(42);
    EXPECT_EQ(old[size - 1], 72U);
    EXPECT_EQ(next[size - 1], 13U);
    EXPECT_EQ(next[size], 72U);
    EXPECT_EQ(next[2 * size], 42U);
    std::size_t borrowed = 0;
    next.for_each_segment([&](std::span<const std::uint32_t>, std::string_view mapped) {
        if (!mapped.empty()) {
            EXPECT_EQ(mapped.data(), bytes->data());
            ++borrowed;
        }
    });
    EXPECT_EQ(borrowed, 1U);
}

} // namespace
} // namespace ulsp::core
