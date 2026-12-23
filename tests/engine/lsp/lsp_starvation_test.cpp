// The interactive pool is never starved by background indexing (spec §6.4,
// plan 101 slice 15), proved by synchronisation rather than by a clock: every
// background index worker is held inside a file's extraction, and hover on an
// open document is still answered, again and again, while not one of those
// files is let go. A hover that queued behind the index, or waited on it,
// would never be answered (the fixture's wait gives up and fails the test).
//
// lsp_latency_test.cpp counts, on the real repository, how often a hover waits
// for anything at all.
#include "../core/gate.hpp"
#include "lsp_fixture.hpp"

#include <memory>

namespace ulsp::test {
namespace {

class LspStarvation : public LspFixture {};

TEST_F(LspStarvation, HoverIsAnsweredWhileEveryIndexWorkerIsHeld) {
    // Shared with the jobs, which may outlive the test body; leaving it opens the gate.
    const auto gate = std::make_shared<Gate>();
    const Opener opener(gate);
    extract_fault_ = [gate](const std::string&) { gate->enter(); };
    start();
    const auto doc = uri("src/config.ts");
    open(doc, slurp(repo() / "src/config.ts"), "typescript");
    ASSERT_TRUE(gate->holds(index_threads_, wait_limit)) << "the index never held every worker";

    constexpr int kHovers = 50;
    for (int i = 0; i < kHovers; ++i) {
        const Reply r = request("textDocument/hover", at(doc, 1, 17)); // parseConfig
        ASSERT_EQ(r.error(), 0) << r.message();
        ASSERT_FALSE(r.result().is_null()) << "hover " << i << " found nothing";
        EXPECT_NE(std::string(r.result().require("contents").require("value").as_string())
                      .find("function parseConfig(path: string): Config"),
                  std::string::npos);
    }
    EXPECT_EQ(gate->held(), index_threads_) << "a held job was let go: the index moved on";
}

TEST_F(LspStarvation, ASettleThatRanOutOfTimeSaysWhatItWaitsFor) {
    const auto gate = std::make_shared<Gate>();
    const Opener opener(gate);
    extract_fault_ = [gate](const std::string&) { gate->enter(); };
    start();
    ASSERT_TRUE(gate->holds(1, wait_limit));
    const Reply r = request("ulsp/settle", R"({"timeoutMs":100})");
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_FALSE(r.result().require("settled").as_bool());
    const auto folder = r.result().require("folders").elements().at(0);
    EXPECT_FALSE(folder.require("finished").as_bool());
    const std::string waiting(folder.require("waitingFor").as_string());
    EXPECT_NE(waiting.find("indexing "), std::string::npos) << waiting;
    // The files on disk were not compared for this request: no count to give.
    EXPECT_FALSE(folder.field("pending").present());
}

} // namespace
} // namespace ulsp::test
