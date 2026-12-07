#include "engine/core/thread_pool.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::core::ConfigError;
using ulsp::core::parse_cgroup_cpu_max;
using ulsp::core::thread_count;

TEST(EnginePoolSizing, TakesTheSmallestLimit) {
    EXPECT_EQ(thread_count(16, std::nullopt, nullptr), 16U);
    EXPECT_EQ(thread_count(16, 2U, nullptr), 2U);
    EXPECT_EQ(thread_count(16, 8U, "3"), 3U);
    EXPECT_EQ(thread_count(4, std::nullopt, "64"), 4U);
}

TEST(EnginePoolSizing, NeverZero) {
    EXPECT_EQ(thread_count(0, std::nullopt, nullptr), 1U); // hardware_concurrency unknown
    EXPECT_EQ(thread_count(8, 0U, nullptr), 1U);
}

TEST(EnginePoolSizing, MalformedEnvIsAConfigErrorNamingTheValue) {
    for (const char* bad : {"", "0", "-1", "four", "4x", " 4"}) {
        try {
            (void)thread_count(8, std::nullopt, bad);
            ADD_FAILURE() << "accepted '" << bad << "'";
        } catch (const ConfigError& e) {
            EXPECT_NE(std::string(e.what()).find("ULSP_MAX_THREADS"), std::string::npos);
        }
    }
}

TEST(EnginePoolSizing, ParsesCgroupCpuMax) {
    EXPECT_EQ(parse_cgroup_cpu_max("max 100000\n"), std::nullopt);
    EXPECT_EQ(parse_cgroup_cpu_max("200000 100000\n"), 2U);
    EXPECT_EQ(parse_cgroup_cpu_max("150000 100000"), 2U); // 1.5 CPUs rounds up
    EXPECT_EQ(parse_cgroup_cpu_max("50000 100000"), 1U);
}

TEST(EnginePoolSizing, GarbageCgroupIsAConfigError) {
    EXPECT_THROW((void)parse_cgroup_cpu_max(""), ConfigError);
    EXPECT_THROW((void)parse_cgroup_cpu_max("max"), ConfigError);
    EXPECT_THROW((void)parse_cgroup_cpu_max("100 0"), ConfigError);
    EXPECT_THROW((void)parse_cgroup_cpu_max("lots 100000"), ConfigError);
}

TEST(EnginePoolSizing, LiveDefaultIsPositive) {
    EXPECT_GE(ulsp::core::default_thread_count(), 1U);
}

} // namespace
