#include "engine/core/thread_pool.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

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

/// A fake cgroup v2 hierarchy: `cpu.max` per level, root first.
class CgroupTree {
public:
    void set(const std::string& relative, const std::string& cpu_max) const {
        const auto dir = dir_.path() / relative;
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "cpu.max") << cpu_max << '\n';
    }

    std::optional<unsigned> limit_for(std::string_view proc_self_cgroup) const {
        return ulsp::core::cgroup_cpu_limit(dir_.path(), proc_self_cgroup);
    }

private:
    ulsp::test::TempDir dir_;
};

TEST(EnginePoolSizing, ChildWithoutAQuotaInheritsItsParents) {
    const CgroupTree tree;
    tree.set("parent", "100000 100000");
    tree.set("parent/child", "max 100000");
    EXPECT_EQ(tree.limit_for("0::/parent/child\n"), 1U);
}

TEST(EnginePoolSizing, TheTightestLevelWinsWhereverItIs) {
    const CgroupTree tree;
    tree.set("a", "400000 100000");
    tree.set("a/b", "200000 100000");
    tree.set("a/b/c", "300000 100000");
    EXPECT_EQ(tree.limit_for("0::/a/b/c\n"), 2U);
}

TEST(EnginePoolSizing, NoQuotaAnywhereOrNoV2LineIsUnlimited) {
    const CgroupTree tree;
    tree.set("a", "max 100000");
    EXPECT_EQ(tree.limit_for("0::/a/b\n"), std::nullopt);  // b has no cpu.max of its own
    EXPECT_EQ(tree.limit_for("1:cpu:/a\n"), std::nullopt); // cgroup v1 only
    EXPECT_EQ(tree.limit_for("0::/../outside\n"), std::nullopt);
    EXPECT_EQ(tree.limit_for(""), std::nullopt);
}

TEST(EnginePoolSizing, TheV2LineIsFoundAmongV1Lines) {
    const CgroupTree tree;
    tree.set("svc", "300000 100000");
    EXPECT_EQ(tree.limit_for("12:memory:/x\n0::/svc\n"), 3U);
    EXPECT_EQ(tree.limit_for("0::/svc"), 3U); // no trailing newline
}

TEST(EnginePoolSizing, OnlyAWholeDotDotComponentLeavesTheRoot) {
    const CgroupTree tree;
    tree.set("build..test", "100000 100000");
    EXPECT_EQ(tree.limit_for("0::/build..test\n"), 1U);
    EXPECT_EQ(tree.limit_for("0::/build..test/..\n"), std::nullopt);
}

TEST(EnginePoolSizing, LiveDefaultIsPositive) {
    EXPECT_GE(ulsp::core::default_thread_count(), 1U);
}

} // namespace
