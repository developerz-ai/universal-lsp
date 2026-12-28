#include "engine/core/file_time.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

namespace ulsp::core {
namespace {

struct Time {
    std::int64_t tv_sec;
    std::uint32_t tv_nsec;
};

TEST(EngineFileTime, IsNanosecondsSince1970) {
    EXPECT_EQ(file_time_ns(Time{0, 0}), 0);
    EXPECT_EQ(file_time_ns(Time{1'766'894'400, 7}), 1'766'894'400'000'000'007);
    EXPECT_EQ(file_time_ns(Time{-1, 999'999'999}), -1) << "1969";
}

TEST(EngineFileTime, ATimeThatAnInt64HasNoNumberForIsTheLastOne) {
    constexpr auto most = std::numeric_limits<std::int64_t>::max();
    const auto last = file_time_ns(Time{32'503'680'000, 0});
    EXPECT_GT(last, file_time_ns(Time{9'000'000'000, 0})) << "the year 3000 after 2255";
    EXPECT_EQ(file_time_ns(Time{most, 0}), last);
    EXPECT_EQ(file_time_ns(Time{most, 999'999'999}), last + 999'999'999) << "and no overflow";
    EXPECT_EQ(file_time_ns(Time{std::numeric_limits<std::int64_t>::min(), 0}), -last);
}

} // namespace
} // namespace ulsp::core
