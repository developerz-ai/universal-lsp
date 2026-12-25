// A tool called right after a write is about the files as they are: what the write holds is in
// the answer, or the answer says that it may be missing.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

using McpFresh = McpFixture;

TEST_F(McpFresh, TheFirstExploreAfterAWriteShowsIt) {
    start();
    write_file("src/fresh.ts", "import { parseConfig } from './config';\n"
                               "export function justWritten(): void {\n  parseConfig('x');\n}\n");
    const auto explored = call("explore", R"({"query":"justWritten"})");
    EXPECT_TRUE(explored.text.starts_with("status: ok\n")) << explored.text;
    EXPECT_NE(explored.text.find("export function justWritten(): void {"), std::string::npos)
        << explored.text;
    EXPECT_NE(explored.text.find("pending 0 files"), std::string::npos) << explored.text;
    const auto callers = call("relations", R"({"handle":"parseConfig"})");
    EXPECT_NE(callers.text.find("justWritten"), std::string::npos) << callers.text;
}

TEST_F(McpFresh, ANameThatAPendingFileMayHaveIsPartialNotOk) {
    start();
    // More than a request takes in at once, and nobody else gets to the rest meanwhile.
    const auto slots = registry_->options().host.slots;
    const auto one = slots->try_take();
    const auto two = slots->try_take();
    for (int i = 0; i < 300; ++i) {
        const std::string n = std::to_string(i);
        spit(repo() / ("burst/b" + n + ".ts"),
             "export function burstFn" + n + "(): number {\n  return " + n + ";\n}\n");
    }
    events_->add(repo(), "burst/", watch::WatchEvent::Kind::subtree);
    const auto there = call("explore", R"({"query":"burstFn217"})");
    EXPECT_TRUE(there.text.starts_with("status: ok\n")) << there.text;
    EXPECT_NE(there.text.find("return 217;"), std::string::npos) << there.text;
    for (const std::string asked : {"parseConfigs", "zqxGoneFn"}) {
        const auto missing = call("explore", R"({"query":")" + asked + R"("})");
        EXPECT_TRUE(missing.text.starts_with("status: partial\n")) << missing.text;
        EXPECT_NE(missing.text.find("changed on disk since the index was made may have it"),
                  std::string::npos)
            << missing.text;
        ASSERT_FALSE(missing.next().empty()) << missing.text;
        EXPECT_EQ(missing.next().front().tool, "settle");
    }
}

} // namespace
} // namespace ulsp::test
