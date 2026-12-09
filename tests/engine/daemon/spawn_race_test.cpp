// The spawn race as processes (ADR 0013, plan 101 slice 16): sixteen shims
// started at once start exactly one daemon. Its own suite because it is the
// heaviest process test: seventeen sanitized `ulsp` processes start together
// (CMakeLists.txt gives it every core of a CI runner).
#include "daemon_fixture.hpp"

#include <set>
#include <vector>

namespace {

using namespace ulsp;
using test::field;

class DaemonSpawnRaceTest : public test::DaemonWorld {};

TEST_F(DaemonSpawnRaceTest, SixteenShimsStartedAtOnceStartExactlyOneDaemon) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    std::vector<std::unique_ptr<test::Process>> shims;
    shims.reserve(16);
    for (int i = 0; i < 16; ++i) {
        shims.push_back(ulsp({"serve", "--mcp"}, repo("a")));
    }
    std::set<std::string> pids;
    for (auto& shim : shims) {
        test::McpClient client(*shim);
        client.initialize();
        pids.insert(field(client.tool("status"), "pid"));
    }
    EXPECT_EQ(pids.size(), 1U) << "every shim reached the same daemon";
    EXPECT_FALSE(pids.begin()->empty());
    for (auto& shim : shims) {
        shim->close_input();
        EXPECT_EQ(shim->wait(), 0);
    }
    EXPECT_EQ(std::to_string(daemon_pid()), *pids.begin());
}

} // namespace
