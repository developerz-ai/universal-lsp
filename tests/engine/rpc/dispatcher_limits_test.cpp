// What one session may ask at a time (rpc::max_batch, rpc::max_pending).
#include "engine/rpc/dispatcher.hpp"
#include "harness.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <future>
#include <string>

namespace {

using ulsp::rpc::ErrorCode;
using ulsp::rpc::Exec;
using ulsp::rpc::MethodOptions;
using ulsp::rpc::Protocol;
using ulsp::rpc::RequestContext;
using ulsp::test::error_code;
using ulsp::test::Harness;
using ulsp::test::parse;

void make_running(Harness& h) {
    h.dispatcher.lifecycle().initialize_answered();
    h.dispatcher.lifecycle().initialized();
}

TEST(EngineDispatcherLimits, ABatchOverTheLimitGetsOneErrorAndRunsNothing) {
    Harness h(Protocol::mcp);
    make_running(h);
    int ran = 0;
    h.dispatcher.add_request(
        "count",
        [&](RequestContext& context) {
            ++ran;
            return context.out().null();
        },
        MethodOptions{Exec::io_thread, {}});
    const auto batch = [](std::size_t size) {
        std::string body = "[";
        for (std::size_t i = 0; i < size; ++i) {
            body += (i == 0 ? "" : ",") + (R"({"jsonrpc":"2.0","id":)" + std::to_string(i)) +
                    R"(,"method":"count"})";
        }
        return body + "]";
    };
    h.send(batch(ulsp::rpc::max_batch));
    EXPECT_EQ(ran, static_cast<int>(ulsp::rpc::max_batch));
    h.send(batch(ulsp::rpc::max_batch + 1));
    EXPECT_EQ(ran, static_cast<int>(ulsp::rpc::max_batch)) << "none of the larger one ran";
    const auto answers = h.out.wait_for(2);
    EXPECT_EQ(parse(answers[0]).root().elements().size(), ulsp::rpc::max_batch);
    EXPECT_EQ(error_code(answers[1]), static_cast<std::int64_t>(ErrorCode::invalid_request));
    EXPECT_NE(answers[1].find("a batch of 257 messages: at most 256"), std::string::npos)
        << answers[1];
}

TEST(EngineDispatcherLimits, OneThatIsFullSaysWhenItHasRoomAgain) {
    Harness h(Protocol::mcp);
    make_running(h);
    std::promise<void> go;
    const std::shared_future<void> gate = go.get_future().share();
    h.dispatcher.add_request("wait", [gate](RequestContext& context) {
        gate.wait();
        return context.out().null();
    });
    std::atomic<int> room = 0;
    h.dispatcher.on_room([&] { ++room; });
    for (std::size_t i = 1; i <= ulsp::rpc::max_pending; ++i) {
        EXPECT_FALSE(h.dispatcher.full()) << i;
        h.send(R"({"jsonrpc":"2.0","id":)" + std::to_string(i) + R"(,"method":"wait"})");
    }
    EXPECT_TRUE(h.dispatcher.full());
    EXPECT_EQ(room, 0);
    go.set_value();
    h.settle();
    EXPECT_EQ(room, 1);
    EXPECT_FALSE(h.dispatcher.full());
}

} // namespace
