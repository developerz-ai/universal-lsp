// `dedup: true` leaves out source this session already has. "Already has" is what an
// answer held whole when it went out, not what a tool meant to show: a body that a budget
// cut and a later answer calls "sent earlier" is a body nobody ever sees.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

class EngineMcpDedup : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        // `huge` is more than an answer holds, `tall` more lines than explore shows of a body.
        std::string text = "def small():\n    return 1\n\n\ndef huge():\n";
        const std::string filler(200, 'z');
        for (int i = 0; i < 200; ++i) {
            text += "    x" + std::to_string(i) + " = \"" + filler + "\"\n";
        }
        text += "    return \"end of huge\"\n\n\ndef tall():\n";
        for (int i = 0; i < 400; ++i) {
            text += "    y" + std::to_string(i) + " = 1\n";
        }
        text += "    return \"end of tall\"\n";
        spit(repo() / "bodies.py", text);
        start();
    }

    static constexpr std::string_view sent = "sent earlier in this session";
};

TEST_F(EngineMcpDedup, ABodyThatWasCutWasNotSent) {
    const auto cut = call("symbol", R"({"handle":"huge"})");
    ASSERT_FALSE(has(cut, "end of huge")) << "the answer held it all: the case is not tested";
    const auto again = call("symbol", R"({"handle":"huge","dedup":true})");
    EXPECT_FALSE(has(again, sent)) << again.text;
    EXPECT_TRUE(has(again, "x0 = ")) << again.text;

    const auto head = call("explore", R"({"query":"tall"})");
    ASSERT_FALSE(has(head, "\ty200 = 1") || has(head, "    y200 = 1")) << head.text;
    const auto whole = call("symbol", R"({"handle":"tall","dedup":true})");
    EXPECT_FALSE(has(whole, sent)) << whole.text;
    EXPECT_TRUE(has(whole, "    y200 = 1")) << whole.text;
}

TEST_F(EngineMcpDedup, WhatOneToolSentTheOtherNames) {
    ASSERT_TRUE(has(call("symbol", R"({"handle":"small"})"), "1\tdef small():"));
    const auto named = call("explore", R"({"query":"small","dedup":true})");
    EXPECT_FALSE(has(named, "1\tdef small():")) << named.text;
    EXPECT_TRUE(has(named, "**`bodies.py`** — small(function): source sent earlier")) << named.text;
    EXPECT_TRUE(has(named, "(1 sent earlier)")) << named.text;

    ASSERT_TRUE(has(call("explore", R"({"query":"Store"})"), "class Store:"));
    const auto symbol = call("symbol", R"({"handle":"Store","dedup":true})");
    EXPECT_TRUE(has(symbol, sent)) << symbol.text;
}

} // namespace
