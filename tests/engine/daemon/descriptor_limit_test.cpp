// The files a daemon may have open. A shell gives its programs 1024, macOS 256; a daemon takes one
// for each session and three for each workspace, and is started by whichever session came first.
// At the limit a repository could not be watched, and one that could not be listed was empty.
#include "daemon_fixture.hpp"

#include <gtest/gtest.h>
#include <sys/resource.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace ulsp;

class DaemonDescriptorLimit : public test::DaemonWorld {
protected:
    /// The soft limit on open files of the process `pid`.
    static rlim_t limit_of(ProcessId pid) {
        std::ifstream limits("/proc/" + std::to_string(pid) + "/limits");
        for (std::string line; std::getline(limits, line);) {
            if (line.starts_with("Max open files")) {
                std::istringstream fields(line.substr(sizeof("Max open files") - 1));
                rlim_t soft = 0;
                fields >> soft;
                return soft;
            }
        }
        return 0;
    }
};

TEST_F(DaemonDescriptorLimit, IsTheOneTheSystemAllowsAndNotThatOfAShell) {
    rlimit before{};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &before), 0);
    if (before.rlim_max <= 512) {
        GTEST_SKIP() << "the system allows no more";
    }
    const rlimit shell{256, before.rlim_max};
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &shell), 0);
    test::make_chain_repo(repo("a"), "alpha", 3);
    const auto session = mcp(repo("a"));
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &before), 0);
    const auto pid = daemon_pid();
    ASSERT_NE(pid, 0);
    EXPECT_EQ(limit_of(pid), std::min<rlim_t>(before.rlim_max, 65536));
}

} // namespace
