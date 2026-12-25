// A tool called right after a write is about the files as they are: what the write holds is in
// the answer, or the answer says that it may be missing.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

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

TEST_F(McpFresh, WhatPendingFilesMayHaveMakesTheAnswerPartial) {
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
    EXPECT_TRUE(there.text.starts_with("status: partial\n")) << there.text;
    EXPECT_NE(there.text.find("return 217;"), std::string::npos) << there.text;
    const std::string outside = "/elsewhere/gone.ts:3:1";
    auto checkout = repo();
#if !defined(_WIN32)
    checkout = scratch_.path() / "link"; // the root is where it leads
    fs::create_directory_symlink(repo(), checkout);
#endif
    const std::string inside = (checkout / "src/gone.ts").generic_string() + ":3:1";
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"explore", R"({"query":"parseConfigs"})"},
             {"explore", R"({"query":"zqxGoneFn"})"},
             {"symbol", R"({"handle":"zqxGoneFn"})"},
             {"relations", R"({"handle":"zqxGoneFn"})"},
             {"path", R"({"from":"parseConfig","to":"zqxGoneFn"})"},
             {"impact", R"({"handles":["zqxGoneFn"]})"},
             {"impact", R"({"handles":["parseConfig","zqxGoneFn"]})"},
             {"trace_to_symbols", R"({"trace":"    at f ()" + inside + R"()\n"})"}}) {
        const auto missing = call(tool, arguments);
        const auto of = tool + " " + arguments + "\n" + missing.text;
        EXPECT_TRUE(missing.text.starts_with("status: partial\n")) << of;
        EXPECT_NE(missing.text.find("files not indexed yet"), std::string::npos) << of;
        ASSERT_FALSE(missing.next().empty()) << of;
        EXPECT_EQ(missing.next().front().tool, "settle") << of;
    }
    // Of what is found the pending ones may be a user: no tool says `ok` before they are read.
    const auto found = call("impact", R"({"handles":["parseConfig"]})");
    EXPECT_TRUE(found.text.starts_with("status: partial\n")) << found.text;
    const auto traced = call("trace_to_symbols", R"({"trace":"    at f ()" +
                                                     (repo() / "burst/b9.ts").generic_string() +
                                                     R"(:2:3)\n    at g ()" + outside + R"()\n"})");
    EXPECT_TRUE(traced.text.starts_with("status: partial\n")) << traced.text;
    EXPECT_NE(traced.text.find("burstFn9"), std::string::npos) << traced.text;
}

} // namespace
} // namespace ulsp::test
