// A rename that takes in what may be its own asks again for what that brings, round after round,
// and for a name in thousands of files that is more than one answer. What the next call goes on
// with is the last round: with the first, each call would spend its time on what was done before.
#include "../core/looked_at_clock.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <string>

namespace ulsp::test {
namespace {

class EngineMcpRenameRounds : public McpFixture {
protected:
    /// `Step0` has `add` and `one0`, and each after it fits what the one before it asks for:
    /// whoever takes the first in finds the next, and no sooner.
    void write_chain(int links, int files) {
        std::string chain;
        for (int i = 0; i < links; ++i) {
            const auto n = std::to_string(i);
            const auto next = std::to_string(i + 1);
            chain += "export class Step" + n + " {\n  add(): void {}\n  one" + n +
                     "(): void {}\n  one" + next + "(): void {}\n}\n";
            chain += "export interface Port" + next + " {\n  add(): void;\n  one" + next +
                     "(): void;\n}\n";
        }
        spit(repo() / "chain.ts", chain);
        for (int i = 0; i < files; ++i) {
            spit(repo() / ("use" + std::to_string(i) + ".ts"),
                 "export function run(x: any) {\n  x.add();\n}\n");
        }
    }

    std::int64_t looks_of(const std::string& ask) {
        const auto from = looked_at_.now();
        last_ = call("rename", ask).text;
        return (looked_at_.now() - from) / std::chrono::milliseconds{1};
    }

    static bool is_whole(const std::string& answer) {
        return answer.starts_with("status: preview\n") &&
               answer.find("apply is refused") == std::string::npos;
    }

    LookedAtClock looked_at_;
    std::string last_;
    const std::string ask_ =
        R"({"handle":"chain.ts:Step0.add","new_name":"put","allow_heuristic":true})";
};

TEST_F(EngineMcpRenameRounds, TheSameCallBeginsWithTheLastRound) {
    tool_clock_ = &looked_at_;
    write_chain(6, 12);
    start(true, std::chrono::milliseconds{60'000});
    const auto first = looks_of(ask_);
    ASSERT_TRUE(is_whole(last_)) << last_;
    const auto answer = last_;
    ASSERT_NE(answer.find("Port6.add"), std::string::npos) << answer; // through all of them
    const auto second = looks_of(ask_);
    EXPECT_EQ(last_, answer);
    EXPECT_LT(second * 2, first) << second << " of " << first;
}

TEST_F(EngineMcpRenameRounds, WithTimeForARoundEachCallGetsFurther) {
    constexpr std::int64_t time = 60'000;
    tool_clock_ = &looked_at_;
    write_chain(6, 12);
    start(true, std::chrono::milliseconds{time});
    const auto all = looks_of(R"({"handle":"chain.ts:Step0.add","new_name":"put"})");
    looked_at_.step = time / (all * 2) + 1; // each call may look twice as often as one round does
    int calls = 0;
    do {
        ASSERT_LT(++calls, 20) << last_;
        last_ = call("rename", ask_).text;
    } while (!is_whole(last_));
    EXPECT_GT(calls, 1);
    EXPECT_NE(last_.find("Port6.add"), std::string::npos) << last_;
}

// How many milliseconds each look at the clock takes, of the 1,000 an answer has.
class EngineMcpRenameInTime : public EngineMcpRenameRounds,
                              public testing::WithParamInterface<int> {};

// What the search found is judged to its end, whatever time that left: `json.load()` beside
// `load()` is listed with it, and the text says that it is another's. Each place that nobody came
// to counted as one that may be meant, and allow_heuristic wrote it.
TEST_P(EngineMcpRenameInTime, WhatIsWrittenIsNoMatterOfTime) {
    spit(repo() / "store.py", "def load(name):\n    return name\n");
    for (int i = 0; i < 12; ++i) {
        spit(repo() / ("use" + std::to_string(i) + ".py"),
             "import json\n\nfrom store import load\n\n\ndef run(path):\n"
             "    return load(path), json.load(path)\n");
    }
    tool_clock_ = &looked_at_;
    start(true, std::chrono::milliseconds{1000});
    looked_at_.step = GetParam();
    for (int calls = 0; calls == 0 || !is_whole(last_); ++calls) {
        ASSERT_LT(calls, 20) << last_;
        last_ = call("rename",
                     R"({"handle":"store.py:load","new_name":"fetch","allow_heuristic":true})")
                    .text;
    }
    // The definition, and the import and the call in each of the twelve.
    EXPECT_NE(last_.find(": 25 edits in 13 files planned"), std::string::npos) << last_;
    EXPECT_NE(last_.find("return fetch(path), json.load(path)"), std::string::npos) << last_;
    EXPECT_EQ(last_.find("json.fetch"), std::string::npos) << last_;
}

INSTANTIATE_TEST_SUITE_P(Steps, EngineMcpRenameInTime, testing::Range(1, 20));

} // namespace
} // namespace ulsp::test
