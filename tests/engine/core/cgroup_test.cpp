// The limits a container or a systemd unit sets, read from a directory that stands for the machine:
// what /proc says of this process's cgroup and of the mounts, and the files of the groups.
#include "engine/core/cgroup.hpp"
#include "engine/core/error.hpp"
#include "spit.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace {

using ulsp::core::ConfigError;
using ulsp::core::parse_cgroup_cpu_max;

constexpr std::uint64_t mib = std::uint64_t{1} << 20;

/// A line of mountinfo: the group `root` of the tree of v2 stands at `at`. `ids`: its own, and that
/// of the mount it is mounted on, /sys here.
std::string v2_mount(const std::string& root, const std::string& at = "/sys/fs/cgroup",
                     const std::string& ids = "37 27") {
    return ids + " 0:31 " + root + " " + at +
           " rw,nosuid shared:9 - cgroup2 cgroup2 rw,nsdelegate\n";
}

/// An empty directory in memory at `at`.
std::string tmpfs(const std::string& ids, const std::string& at) {
    return ids + " 0:40 / " + at + " rw - tmpfs tmpfs rw\n";
}

/// The same of the tree of v1 that has `controllers`, where a distribution mounts it.
std::string v1_mount(const std::string& root, const std::string& controllers) {
    return "38 27 0:32 " + root + " /sys/fs/cgroup/" + controllers +
           " ro,nosuid - cgroup cgroup rw," + controllers + "\n";
}

class Machine {
public:
    /// This process is in `groups` (/proc/self/cgroup), and sees `mounts` beside its disk.
    Machine(const std::string& groups, const std::string& mounts) {
        put("/proc/self/cgroup", groups);
        put("/proc/self/mountinfo", "27 28 0:23 / /sys rw - sysfs sysfs rw\n" + mounts +
                                        "28 1 8:1 / / rw - ext4 /dev/sda1 rw\n");
    }

    void put(const std::string& path, const std::string& value) const {
        ulsp::test::spit(dir_.path() / std::filesystem::path(path).relative_path(), value);
    }

    std::optional<unsigned> cpus() const { return ulsp::core::cgroup_cpu_limit(dir_.path()); }

    std::optional<std::uint64_t> memory() const {
        return ulsp::core::cgroup_memory_limit(dir_.path());
    }

private:
    ulsp::test::TempDir dir_;
};

TEST(EngineCgroup, ParsesCpuMax) {
    EXPECT_EQ(parse_cgroup_cpu_max("max 100000\n"), std::nullopt);
    EXPECT_EQ(parse_cgroup_cpu_max("200000 100000\n"), 2U);
    EXPECT_EQ(parse_cgroup_cpu_max("150000 100000"), 2U); // 1.5 CPUs rounds up
    EXPECT_EQ(parse_cgroup_cpu_max("50000 100000"), 1U);
}

TEST(EngineCgroup, GarbageIsAConfigError) {
    EXPECT_THROW((void)parse_cgroup_cpu_max(""), ConfigError);
    EXPECT_THROW((void)parse_cgroup_cpu_max("max"), ConfigError);
    EXPECT_THROW((void)parse_cgroup_cpu_max("100 0"), ConfigError);
    EXPECT_THROW((void)parse_cgroup_cpu_max("lots 100000"), ConfigError);
    const Machine box("0::/a\n", v2_mount("/"));
    box.put("/sys/fs/cgroup/a/memory.max", "1g\n");
    EXPECT_THROW((void)box.memory(), ConfigError);
}

TEST(EngineCgroup, TheTightestLevelWinsWhereverItIs) {
    const Machine box("0::/a/b/c\n", v2_mount("/"));
    box.put("/sys/fs/cgroup/a/cpu.max", "400000 100000\n");
    box.put("/sys/fs/cgroup/a/b/c/cpu.max", "max 100000\n");
    EXPECT_EQ(box.cpus(), 4U) << "a child without a quota has its parent's";
    box.put("/sys/fs/cgroup/a/b/cpu.max", "200000 100000\n");
    box.put("/sys/fs/cgroup/a/b/c/cpu.max", "300000 100000\n");
    EXPECT_EQ(box.cpus(), 2U);

    box.put("/sys/fs/cgroup/a/memory.max", "4294967296\n");
    box.put("/sys/fs/cgroup/a/memory.high", "max\n");
    box.put("/sys/fs/cgroup/a/b/memory.max", "max\n");
    EXPECT_EQ(box.memory(), 4096 * mib);
    box.put("/sys/fs/cgroup/a/b/memory.high", "1073741824\n"); // held back there, killed at 4 GiB
    EXPECT_EQ(box.memory(), 1024 * mib);
}

TEST(EngineCgroup, NoLimitOnTheWayIsNone) {
    const Machine box("0::/a/b\n", v2_mount("/"));
    EXPECT_EQ(box.cpus(), std::nullopt);
    EXPECT_EQ(box.memory(), std::nullopt);
    box.put("/sys/fs/cgroup/a/cpu.max", "max 100000\n");
    box.put("/sys/fs/cgroup/a/memory.max", "max\n");
    EXPECT_EQ(box.cpus(), std::nullopt);
    EXPECT_EQ(box.memory(), std::nullopt);
    const ulsp::test::TempDir no_proc; // macOS, Windows
    EXPECT_EQ(ulsp::core::cgroup_cpu_limit(no_proc.path()), std::nullopt);
    EXPECT_EQ(ulsp::core::cgroup_memory_limit(no_proc.path()), std::nullopt);
}

// With a namespace of its own (docker's default on v2) a container is at the root of what it sees.
TEST(EngineCgroup, AContainerThatSeesItsOwnGroupAsTheRoot) {
    const Machine box("0::/\n", v2_mount("/"));
    box.put("/sys/fs/cgroup/memory.max", "536870912\n");
    box.put("/sys/fs/cgroup/cpu.max", "150000 100000\n");
    EXPECT_EQ(box.memory(), 512 * mib);
    EXPECT_EQ(box.cpus(), 2U);
}

// Without one (`--cgroupns=host`) it reads its group's name on the host, and what is mounted is the
// whole tree, its own group, or one in between, whose name is no directory then.
TEST(EngineCgroup, TheMountMayBeginAnywhereAboveTheGroup) {
    const std::string group = "0::/tenant/job\n";
    {
        const Machine box(group, v2_mount("/"));
        box.put("/sys/fs/cgroup/tenant/job/memory.max", "536870912\n");
        EXPECT_EQ(box.memory(), 512 * mib);
    }
    {
        const Machine box(group, v2_mount("/tenant"));
        box.put("/sys/fs/cgroup/memory.max", "2147483648\n");
        box.put("/sys/fs/cgroup/job/memory.max", "536870912\n");
        box.put("/sys/fs/cgroup/job/cpu.max", "100000 100000\n");
        EXPECT_EQ(box.memory(), 512 * mib);
        EXPECT_EQ(box.cpus(), 1U);
    }
    {
        const Machine box(group, v2_mount("/tenant/job"));
        box.put("/sys/fs/cgroup/memory.max", "536870912\n");
        EXPECT_EQ(box.memory(), 512 * mib);
    }
}

// Docker in Docker mounts its own tree over the one it was given: both are listed, one is seen.
TEST(EngineCgroup, AMountThatLiesUnderAnotherSaysNothing) {
    const std::string on_the_first = "40 37";
    const Machine box("0::/tenant/job\n",
                      v2_mount("/tenant") + v2_mount("/other", "/sys/fs/cgroup", on_the_first));
    box.put("/sys/fs/cgroup/memory.max", "1024\n");
    EXPECT_EQ(box.memory(), std::nullopt);
    const Machine seen("0::/tenant/job\n",
                       v2_mount("/other") + v2_mount("/tenant", "/sys/fs/cgroup", on_the_first));
    seen.put("/sys/fs/cgroup/job/memory.max", "536870912\n");
    EXPECT_EQ(seen.memory(), 512 * mib);
}

// The path of a mount goes through all that is mounted above it, and may lead into another tree.
TEST(EngineCgroup, AMountUnderADirectoryThatWasMountedOverSaysNothing) {
    for (const std::string& over : {tmpfs("40 27", "/sys/fs"), tmpfs("40 27", "/sys")}) {
        for (const std::string& mounts : {v2_mount("/") + over, over + v2_mount("/")}) {
            const Machine box("0::/job\n", mounts);
            box.put("/sys/fs/cgroup/job/memory.max", "1024\n");
            box.put("/sys/fs/cgroup/job/cpu.max", "100000 100000\n");
            EXPECT_EQ(box.memory(), std::nullopt) << mounts;
            EXPECT_EQ(box.cpus(), std::nullopt) << mounts;
        }
    }
    // One it stands on, one beside it, and one over "/", which no path goes through.
    for (const std::string& beside :
         {tmpfs("40 27", "/sys/fs"), tmpfs("40 27", "/sys/fs/cg"), tmpfs("40 28", "/")}) {
        const std::string ids = beside.find(" /sys/fs ") == std::string::npos ? "41 27" : "41 40";
        const Machine box("0::/job\n", beside + v2_mount("/", "/sys/fs/cgroup", ids));
        box.put("/sys/fs/cgroup/job/memory.max", "536870912\n");
        EXPECT_EQ(box.memory(), 512 * mib) << beside;
    }
}

TEST(EngineCgroup, AGroupThatAnotherIsMountedOverSaysNothing) {
    const Machine box("0::/tenant/job/part\n",
                      v2_mount("/") + v2_mount("/other", "/sys/fs/cgroup/tenant/job", "40 37"));
    box.put("/sys/fs/cgroup/tenant/cpu.max", "400000 100000\n");
    box.put("/sys/fs/cgroup/tenant/job/cpu.max", "100000 100000\n");
    box.put("/sys/fs/cgroup/tenant/job/part/cpu.max", "200000 100000\n");
    EXPECT_EQ(box.cpus(), 4U) << "what is above it still holds";
    const Machine own("0::/tenant/job\n",
                      v2_mount("/") +
                          v2_mount("/tenant/job", "/sys/fs/cgroup/tenant/job", "40 37"));
    own.put("/sys/fs/cgroup/tenant/job/cpu.max", "100000 100000\n");
    EXPECT_EQ(own.cpus(), 1U) << "its own group, by another mount";
}

#if !defined(_WIN32) // which has no groups, nor a directory whose name ends in a space
// The kernel writes the group's name as it is: `/job ` and `/job` are two.
TEST(EngineCgroup, ASpaceAtTheEndOfItsNameIsOfTheName) {
    const Machine box("0::/job \n", v2_mount("/"));
    box.put("/sys/fs/cgroup/job/memory.max", "1024\n");
    box.put("/sys/fs/cgroup/job /memory.max", "536870912\n");
    box.put("/sys/fs/cgroup/job /cpu.max", "100000 100000\n");
    EXPECT_EQ(box.memory(), 512 * mib);
    EXPECT_EQ(box.cpus(), 1U);
}
#endif

TEST(EngineCgroup, AMountThatTheGroupIsNotInSaysNothing) {
    for (const std::string root : {"/tenant", "/other", "/../job"}) {
        const Machine box("0::/tenants/job\n", v2_mount(root));
        box.put("/sys/fs/cgroup/memory.max", "536870912\n");
        EXPECT_EQ(box.memory(), std::nullopt) << root;
    }
    const Machine left("0::/../outside\n", v2_mount("/"));
    left.put("/sys/fs/cgroup/memory.max", "536870912\n");
    left.put("/sys/fs/outside/memory.max", "536870912\n");
    EXPECT_EQ(left.memory(), std::nullopt) << "it was moved out of its namespace";
    const Machine dots("0::/build..test\n", v2_mount("/"));
    dots.put("/sys/fs/cgroup/build..test/memory.max", "536870912\n");
    EXPECT_EQ(dots.memory(), 512 * mib) << "a name like any other";
}

// Mounted before the namespace was made: it stands for a group above this one's.
TEST(EngineCgroup, TheLimitsOfAGroupAboveTheNamespaceHold) {
    const Machine box("0::/job\n", v2_mount("/../.."));
    box.put("/sys/fs/cgroup/memory.max", "536870912\n");
    box.put("/sys/fs/cgroup/job/memory.max", "1024\n"); // another's, two levels up
    EXPECT_EQ(box.memory(), 512 * mib);
}

const std::string docker_v1 = "12:devices:/docker/1\n9:memory:/docker/1\n4:cpu,cpuacct:/docker/1\n"
                              "1:name=systemd:/docker/1\n0::/system.slice/containerd.service\n";

TEST(EngineCgroup, TheTreesOfV1EachHaveTheirOwnMount) {
    const Machine box(docker_v1, v1_mount("/docker/1", "devices") +
                                     v1_mount("/docker/1", "memory") +
                                     v1_mount("/docker/1", "cpu,cpuacct"));
    box.put("/sys/fs/cgroup/devices/memory.limit_in_bytes", "1024\n"); // no such file there
    box.put("/sys/fs/cgroup/memory/memory.limit_in_bytes", "536870912\n");
    box.put("/sys/fs/cgroup/cpu,cpuacct/cpu.cfs_quota_us", "150000\n");
    box.put("/sys/fs/cgroup/cpu,cpuacct/cpu.cfs_period_us", "100000\n");
    EXPECT_EQ(box.memory(), 512 * mib);
    EXPECT_EQ(box.cpus(), 2U);
}

TEST(EngineCgroup, NoLimitOfV1IsNone) {
    const Machine box(docker_v1, v1_mount("/", "memory") + v1_mount("/", "cpu,cpuacct"));
    box.put("/sys/fs/cgroup/memory/docker/1/memory.limit_in_bytes", "9223372036854771712\n");
    box.put("/sys/fs/cgroup/cpu,cpuacct/docker/1/cpu.cfs_quota_us", "-1\n");
    box.put("/sys/fs/cgroup/cpu,cpuacct/docker/1/cpu.cfs_period_us", "100000\n");
    EXPECT_EQ(box.memory(), std::nullopt);
    EXPECT_EQ(box.cpus(), std::nullopt);
    box.put("/sys/fs/cgroup/memory/docker/memory.limit_in_bytes", "2147483648\n");
    EXPECT_EQ(box.memory(), 2048 * mib) << "but the group above has one";
}

// The limit is of a group above it, which is not mounted: the kernel says it of each group below
// too.
TEST(EngineCgroup, ALimitOfV1AboveWhatIsMountedHolds) {
    const Machine box("9:memory:/tenant/job\n", v1_mount("/tenant/job", "memory"));
    box.put("/sys/fs/cgroup/memory/memory.limit_in_bytes", "9223372036854771712\n");
    const auto stat = [](const std::string& limit) {
        return "cache 4096\nhierarchical_memory_limit " + limit +
               "\nhierarchical_memsw_limit 1024\ntotal_cache 4096\n";
    };
    box.put("/sys/fs/cgroup/memory/memory.stat", stat("9223372036854771712"));
    EXPECT_EQ(box.memory(), std::nullopt);
    box.put("/sys/fs/cgroup/memory/memory.stat", stat("536870912"));
    EXPECT_EQ(box.memory(), 512 * mib);
    box.put("/sys/fs/cgroup/memory/memory.limit_in_bytes", "268435456\n");
    EXPECT_EQ(box.memory(), 256 * mib) << "the kernel's own least one, read at another moment";
    box.put("/sys/fs/cgroup/memory/memory.stat", stat("1g"));
    EXPECT_THROW((void)box.memory(), ConfigError);
}

// systemd's hybrid: the tree of v2 is there, and has neither controller.
TEST(EngineCgroup, TheControllersOfV1AreFoundBesideATreeOfV2) {
    const Machine box("9:memory:/job\n0::/job\n",
                      v2_mount("/", "/sys/fs/cgroup/unified") + v1_mount("/", "memory"));
    box.put("/sys/fs/cgroup/unified/job/cgroup.procs", "1\n");
    box.put("/sys/fs/cgroup/memory/job/memory.limit_in_bytes", "536870912\n");
    EXPECT_EQ(box.memory(), 512 * mib);
}

TEST(EngineCgroup, AMountPointMayHaveASpace) {
    const Machine box("0::/my job\n", v2_mount("/my\\040job", "/run/my\\040groups", "37 28"));
    box.put("/run/my groups/memory.max", "536870912\n");
    EXPECT_EQ(box.memory(), 512 * mib);
}

} // namespace
