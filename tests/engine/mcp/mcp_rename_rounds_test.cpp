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

} // namespace
} // namespace ulsp::test
