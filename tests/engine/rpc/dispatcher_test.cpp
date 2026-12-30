#include "engine/rpc/dispatcher.hpp"
#include "harness.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace {

using ulsp::rpc::ErrorCode;
using ulsp::rpc::Exec;
using ulsp::rpc::JsonValue;
using ulsp::rpc::MethodOptions;
using ulsp::rpc::MutVal;
using ulsp::rpc::Protocol;
using ulsp::rpc::RequestContext;
using ulsp::test::error_code;
using ulsp::test::Harness;
using ulsp::test::parse;
using ulsp::test::wait_limit;

constexpr auto code(ErrorCode c) {
    return static_cast<std::int64_t>(c);
}

void make_running(Harness& h) {
    h.dispatcher.lifecycle().initialize_answered();
    h.dispatcher.lifecycle().initialized();
}

/// Holds a handler until opened or its request is cancelled.
class Gate {
public:
    /// True when the request was cancelled before the gate opened.
    bool hold(const std::stop_token& stop) {
        std::unique_lock lock(mutex_);
        entered_.set_value();
        cv_.wait_for(lock, stop, wait_limit, [this] { return open_; });
        return stop.stop_requested();
    }

    void wait_entered() {
        ASSERT_EQ(entered_future_.wait_for(wait_limit), std::future_status::ready);
    }

    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        cv_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable_any cv_;
    bool open_ = false;
    std::promise<void> entered_;
    std::future<void> entered_future_ = entered_.get_future();
};

MutVal echo_n(RequestContext& context) {
    return context.out().integer(context.params().require("n").as_int());
}

TEST(EngineDispatcher, UnknownRequestIsMethodNotFoundWithItsId) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.send(R"({"jsonrpc":"2.0","id":4,"method":"nope/nothing"})");
    const auto out = h.out.wait_for(1);
    EXPECT_EQ(error_code(out[0]), code(ErrorCode::method_not_found));
    EXPECT_EQ(parse(out[0]).root().require("id").as_int(), 4);
}

TEST(EngineDispatcher, UnknownNotificationIsIgnored) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.dispatcher.add_request("echo", echo_n);
    h.send(R"({"jsonrpc":"2.0","method":"nope/nothing"})");
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"echo","params":{"n":1}})");
    h.settle();
    EXPECT_EQ(h.out.all().size(), 1U);
}

TEST(EngineDispatcher, MalformedJsonIsParseErrorWithNullId) {
    Harness h(Protocol::lsp);
    h.send(R"({"jsonrpc":"2.0","id":1,)");
    const auto out = h.out.wait_for(1);
    EXPECT_EQ(error_code(out[0]), code(ErrorCode::parse_error));
    EXPECT_TRUE(parse(out[0]).root().require("id").is_null());
}

TEST(EngineDispatcher, MalformedEnvelopesAreInvalidRequest) {
    const std::vector<std::string> bad = {
        R"("just a string")",
        R"({"id":1,"method":"echo"})",
        R"({"jsonrpc":"1.0","id":1,"method":"echo"})",
        R"({"jsonrpc":"2.0","id":1,"method":5})",
        R"({"jsonrpc":"2.0","id":1,"method":"echo","params":3})",
        R"({"jsonrpc":"2.0","id":1.5,"method":"echo"})",
        R"({"jsonrpc":"2.0","id":null,"method":"echo"})",
        R"({"jsonrpc":"2.0"})",
        R"([])",
        R"([{"jsonrpc":"2.0","id":1,"method":"echo"}])", // LSP takes no batches
    };
    for (const std::string& message : bad) {
        Harness h(Protocol::lsp);
        make_running(h);
        h.dispatcher.add_request("echo", echo_n);
        h.send(message);
        const auto out = h.out.wait_for(1);
        EXPECT_EQ(error_code(out[0]), code(ErrorCode::invalid_request)) << message;
    }
}

// What a client's serializer makes of params that are none; `shutdown` and `exit` have none.
TEST(EngineDispatcher, NullParamsAreNone) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.dispatcher.add_request("bare", [](RequestContext& context) {
        return context.out().boolean(context.params().present());
    });
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"bare","params":null})");
    EXPECT_EQ(h.out.wait_for(1)[0], R"({"jsonrpc":"2.0","id":1,"result":false})");
}

// A request of the server's own, and what the client says to it: nobody waits for that.
TEST(EngineDispatcher, AsksTheClientAndGoesOnWhateverItAnswers) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.dispatcher.add_request("echo", echo_n);
    h.dispatcher.ask("workspace/diagnostic/refresh");
    h.dispatcher.ask("workspace/diagnostic/refresh");
    const auto out = h.out.wait_for(2);
    EXPECT_EQ(out[0], R"({"jsonrpc":"2.0","id":1,"method":"workspace/diagnostic/refresh"})");
    EXPECT_EQ(out[1], R"({"jsonrpc":"2.0","id":2,"method":"workspace/diagnostic/refresh"})");
    h.send(R"({"jsonrpc":"2.0","id":1,"result":null})");
    h.send(R"({"jsonrpc":"2.0","id":2,"error":{"code":-32601,"message":"no such method"}})");
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"echo","params":{"n":7}})");
    EXPECT_EQ(h.out.wait_for(3)[2], R"({"jsonrpc":"2.0","id":1,"result":7})");
}

TEST(EngineDispatcher, EchoesIntegerAndStringIdsByType) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.dispatcher.add_request("echo", echo_n);
    h.send(R"({"jsonrpc":"2.0","id":"abc","method":"echo","params":{"n":7}})");
    h.settle();
    h.send(R"({"jsonrpc":"2.0","id":9007199254740993,"method":"echo","params":{"n":8}})");
    const auto out = h.out.wait_for(2);
    EXPECT_EQ(out[0], R"({"jsonrpc":"2.0","id":"abc","result":7})");
    EXPECT_EQ(out[1], R"({"jsonrpc":"2.0","id":9007199254740993,"result":8})");
}

TEST(EngineDispatcher, ATypedReadMismatchIsInvalidParamsNamingThePath) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.dispatcher.add_request("echo", echo_n);
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"echo","params":{"n":"seven"}})");
    const auto out = h.out.wait_for(1);
    EXPECT_EQ(error_code(out[0]), code(ErrorCode::invalid_params));
    EXPECT_NE(out[0].find("params.n: expected integer"), std::string::npos) << out[0];
}

TEST(EngineDispatcher, HandlerErrorsMapToTheirCodes) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.dispatcher.add_request("modified", [](RequestContext&) -> MutVal {
        throw ulsp::rpc::RpcError(ErrorCode::content_modified, "test", "stale", "retry");
    });
    h.dispatcher.add_request("bug", [](RequestContext&) -> MutVal {
        throw ulsp::core::InvariantError("test", "broken", "fix the test");
    });
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"modified"})");
    h.settle();
    h.send(R"({"jsonrpc":"2.0","id":2,"method":"bug"})");
    const auto out = h.out.wait_for(2);
    EXPECT_EQ(error_code(out[0]), code(ErrorCode::content_modified));
    EXPECT_EQ(error_code(out[1]), code(ErrorCode::internal_error));
    EXPECT_NE(out[1].find("`ulsp report`"), std::string::npos) << out[1];
}

TEST(EngineDispatcher, OneSerialKeyRunsInArrivalOrder) {
    Harness h(Protocol::lsp);
    make_running(h);
    std::vector<std::int64_t> seen; // one serial key: one writer at a time, no lock needed
    h.dispatcher.add_notification(
        "append",
        [&seen](const JsonValue& params) { seen.push_back(params.require("n").as_int()); },
        MethodOptions{Exec::worker, [](const JsonValue&) { return 7U; }});
    constexpr int count = 500;
    for (int i = 0; i < count; ++i) {
        h.send(R"({"jsonrpc":"2.0","method":"append","params":{"n":)" + std::to_string(i) + "}}");
    }
    h.settle();
    ASSERT_EQ(seen.size(), static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        EXPECT_EQ(seen[static_cast<std::size_t>(i)], i);
    }
}

/// Answers `true` only when two of its calls overlap.
void add_rendezvous(Harness& h, std::mutex& mutex, std::condition_variable& cv, int& arrived,
                    MethodOptions options = {}) {
    h.dispatcher.add_request(
        "rendezvous",
        [&](RequestContext& context) {
            std::unique_lock lock(mutex);
            ++arrived;
            cv.notify_all();
            return context.out().boolean(
                cv.wait_for(lock, wait_limit, [&] { return arrived == 2; }));
        },
        std::move(options));
}

TEST(EngineDispatcher, DifferentSerialKeysRunConcurrently) {
    Harness h(Protocol::lsp);
    make_running(h);
    std::mutex mutex;
    std::condition_variable cv;
    int arrived = 0;
    add_rendezvous(h, mutex, cv, arrived,
                   MethodOptions{Exec::worker, [](const JsonValue& params) {
                                     return params.require("doc").as_uint32();
                                 }});
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"rendezvous","params":{"doc":0}})");
    h.send(R"({"jsonrpc":"2.0","id":2,"method":"rendezvous","params":{"doc":1}})");
    for (const std::string& response : h.out.wait_for(2)) {
        EXPECT_NE(response.find(R"("result":true)"), std::string::npos) << response;
    }
}

// ADR 0023: the queue key decides a message's workspace. A workspace runs on
// at most half the pool (here 1 of 2), so its two calls cannot overlap, and
// the same two calls under two workspaces do.
TEST(EngineDispatcher, MessagesQueueUnderTheWorkspaceTheirKeyNames) {
    Harness h(Protocol::mcp, 2);
    make_running(h);
    std::vector<std::string> methods;
    h.dispatcher.set_queue_key([&methods](std::string_view method, const JsonValue& params) {
        methods.emplace_back(method); // the I/O thread: one caller, no lock needed
        return std::string(params.require("ws").as_string());
    });
    std::mutex mutex;
    std::condition_variable cv;
    int arrived = 0;
    add_rendezvous(h, mutex, cv, arrived);
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"rendezvous","params":{"ws":"a"}})");
    h.send(R"({"jsonrpc":"2.0","id":2,"method":"rendezvous","params":{"ws":"b"}})");
    for (const std::string& response : h.out.wait_for(2)) {
        EXPECT_NE(response.find(R"("result":true)"), std::string::npos) << response;
    }
    EXPECT_EQ(methods, (std::vector<std::string>{"rendezvous", "rendezvous"}));
}

TEST(EngineDispatcher, LspCancelStopsTheJobAndAnswersRequestCancelled) {
    Harness h(Protocol::lsp);
    make_running(h);
    Gate gate;
    std::promise<bool> stopped;
    h.dispatcher.add_request("wait", [&](RequestContext& context) {
        stopped.set_value(gate.hold(context.stop()));
        return context.out().null();
    });
    h.send(R"({"jsonrpc":"2.0","id":5,"method":"wait"})");
    gate.wait_entered();
    h.send(R"({"jsonrpc":"2.0","method":"$/cancelRequest","params":{"id":5}})");
    const auto out = h.out.wait_for(1);
    EXPECT_EQ(error_code(out[0]), code(ErrorCode::request_cancelled));
    EXPECT_EQ(parse(out[0]).root().require("id").as_int(), 5);
    auto observed = stopped.get_future();
    ASSERT_EQ(observed.wait_for(wait_limit), std::future_status::ready);
    EXPECT_TRUE(observed.get()) << "the worker job never saw its stop token fire";
}

// Work that looks at its time and at the stop token as one says of both that the time is up.
TEST(EngineDispatcher, WorkACancelCutShortIsCancelledWhateverItSaysOfItsTime) {
    Harness h(Protocol::lsp);
    make_running(h);
    Gate gate;
    h.dispatcher.add_request("work", [&](RequestContext& context) -> MutVal {
        gate.hold(context.stop());
        throw ulsp::core::BudgetExceeded("test", "not done in time", "ask again");
    });
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"work"})");
    gate.wait_entered();
    h.send(R"({"jsonrpc":"2.0","method":"$/cancelRequest","params":{"id":1}})");
    EXPECT_EQ(error_code(h.out.wait_for(1)[0]), code(ErrorCode::request_cancelled));
}

TEST(EngineDispatcher, CancelledWhileQueuedNeverRunsTheHandler) {
    Harness h(Protocol::lsp, 1);
    make_running(h);
    Gate gate;
    std::atomic<bool> ran{false};
    h.dispatcher.add_request("block", [&](RequestContext& context) {
        gate.hold(context.stop());
        return context.out().null();
    });
    h.dispatcher.add_request("queued", [&](RequestContext& context) {
        ran = true;
        return context.out().null();
    });
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"block"})");
    gate.wait_entered();
    h.send(R"({"jsonrpc":"2.0","id":2,"method":"queued"})"); // one worker: queued behind 1
    h.send(R"({"jsonrpc":"2.0","method":"$/cancelRequest","params":{"id":2}})");
    gate.open();
    const auto out = h.out.wait_for(2);
    EXPECT_EQ(error_code(out[0]), 0);
    EXPECT_EQ(error_code(out[1]), code(ErrorCode::request_cancelled));
    EXPECT_FALSE(ran.load());
}

TEST(EngineDispatcher, McpCancelStopsTheJobAndSendsNoResponse) {
    Harness h(Protocol::mcp);
    make_running(h);
    Gate gate;
    std::promise<bool> stopped;
    h.dispatcher.add_request("wait", [&](RequestContext& context) {
        stopped.set_value(gate.hold(context.stop()));
        return context.out().null();
    });
    h.send(R"({"jsonrpc":"2.0","id":"w","method":"wait"})");
    gate.wait_entered();
    h.send(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":"w"}})");
    auto observed = stopped.get_future();
    ASSERT_EQ(observed.wait_for(wait_limit), std::future_status::ready);
    EXPECT_TRUE(observed.get());
    h.settle();
    EXPECT_TRUE(h.out.all().empty());
}

TEST(EngineDispatcher, ADuplicateInFlightIdIsRejected) {
    Harness h(Protocol::lsp);
    make_running(h);
    Gate gate;
    h.dispatcher.add_request("block", [&](RequestContext& context) {
        gate.hold(context.stop());
        return context.out().null();
    });
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"block"})");
    gate.wait_entered();
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"block"})");
    const auto first = h.out.wait_for(1);
    EXPECT_EQ(error_code(first[0]), code(ErrorCode::invalid_request));
    gate.open();
    const auto out = h.out.wait_for(2);
    EXPECT_EQ(error_code(out[1]), 0);
}

TEST(EngineDispatcher, LifecycleGatesMessagesBeforeInitialize) {
    Harness lsp(Protocol::lsp);
    std::atomic<int> notified{0};
    lsp.dispatcher.add_request("echo", echo_n);
    lsp.dispatcher.add_notification("note", [&](const JsonValue&) { ++notified; });
    lsp.send(R"({"jsonrpc":"2.0","id":1,"method":"echo","params":{"n":1}})");
    lsp.send(R"({"jsonrpc":"2.0","method":"note"})");
    lsp.settle();
    const auto out = lsp.out.wait_for(1);
    EXPECT_EQ(error_code(out[0]), code(ErrorCode::server_not_initialized));
    EXPECT_EQ(notified.load(), 0);

    Harness mcp(Protocol::mcp);
    mcp.dispatcher.add_request("echo", echo_n);
    mcp.send(R"({"jsonrpc":"2.0","id":1,"method":"echo","params":{"n":1}})");
    EXPECT_EQ(error_code(mcp.out.wait_for(1)[0]), code(ErrorCode::invalid_request));
}

TEST(EngineDispatcher, LspProgressIsBeginReportEndThenTheResponse) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.dispatcher.add_request("work", [](RequestContext& context) {
        context.progress(0, 4, "indexing");
        context.progress(2, 4, "half");
        return context.out().null();
    });
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"work","params":{"workDoneToken":"t"}})");
    const auto out = h.out.wait_for(4);
    EXPECT_EQ(
        out[0],
        R"({"jsonrpc":"2.0","method":"$/progress","params":{"token":"t","value":{"kind":"begin","title":"indexing","percentage":0}}})");
    EXPECT_EQ(
        out[1],
        R"({"jsonrpc":"2.0","method":"$/progress","params":{"token":"t","value":{"kind":"report","message":"half","percentage":50}}})");
    EXPECT_EQ(
        out[2],
        R"({"jsonrpc":"2.0","method":"$/progress","params":{"token":"t","value":{"kind":"end"}}})");
    EXPECT_EQ(out[3], R"({"jsonrpc":"2.0","id":1,"result":null})");
}

TEST(EngineDispatcher, McpProgressUsesTheMetaToken) {
    Harness h(Protocol::mcp);
    make_running(h);
    h.dispatcher.add_request("work", [](RequestContext& context) {
        context.progress(1, 2, "half");
        return context.out().object();
    });
    h.dispatcher.add_request("silent", [](RequestContext& context) {
        context.progress(1, 2, "nobody asked");
        return context.out().object();
    });
    h.send(R"({"jsonrpc":"2.0","id":1,"method":"work","params":{"_meta":{"progressToken":7}}})");
    h.settle();
    h.send(R"({"jsonrpc":"2.0","id":2,"method":"silent"})");
    h.settle();
    const auto out = h.out.all();
    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(
        out[0],
        R"({"jsonrpc":"2.0","method":"notifications/progress","params":{"progressToken":7,"progress":1,"total":2,"message":"half"}})");
    EXPECT_EQ(error_code(out[1]), 0);
    EXPECT_EQ(error_code(out[2]), 0);
}

TEST(EngineDispatcher, McpBatchAnswersOneArrayWithoutTheNotifications) {
    Harness h(Protocol::mcp);
    make_running(h);
    h.dispatcher.add_request("echo", echo_n);
    h.send(R"([{"jsonrpc":"2.0","id":1,"method":"echo","params":{"n":1}},)"
           R"({"jsonrpc":"2.0","method":"notifications/whatever"},)"
           R"({"jsonrpc":"2.0","id":2,"method":"echo","params":{"n":2}},)"
           R"({"jsonrpc":"2.0","id":3,"method":"missing"}])");
    h.settle();
    const auto out = h.out.all();
    ASSERT_EQ(out.size(), 1U);
    const ulsp::rpc::JsonDoc doc = parse(out[0]);
    const auto responses = doc.root().elements();
    ASSERT_EQ(responses.size(), 3U);
    std::int64_t ids = 0;
    for (const JsonValue& response : responses) {
        ids += response.require("id").as_int();
    }
    EXPECT_EQ(ids, 6);
}

TEST(EngineDispatcher, ResponsesFromTheClientAreIgnored) {
    Harness h(Protocol::lsp);
    make_running(h);
    h.send(R"({"jsonrpc":"2.0","id":1,"result":{}})");
    h.send(R"({"jsonrpc":"2.0","id":2,"error":{"code":-1,"message":"x"}})");
    h.settle();
    EXPECT_TRUE(h.out.all().empty());
}

// The daemon's connection goes with its dispatcher, and the callback closes it. A
// client killed mid-request has the I/O thread destroy both while the worker that
// finished last is still on its way into the callback: that killed the daemon.
TEST(EngineDispatcher, ItsDestructorWaitsForTheIdleCallback) {
    ulsp::core::FakeClock clock;
    ulsp::core::Logger log(ulsp::test::quiet_log(), clock);
    ulsp::test::CollectingSink out;
    std::optional<ulsp::core::InteractivePool> pool(1);
    auto dispatcher =
        std::make_unique<ulsp::rpc::Dispatcher>(Protocol::mcp, *pool, out.sink(), log);
    dispatcher->lifecycle().initialize_answered();
    dispatcher->lifecycle().initialized();
    std::promise<void> release;
    dispatcher->add_notification("work",
                                 [&](const ulsp::rpc::JsonValue&) { release.get_future().wait(); });
    dispatcher->receive(R"({"jsonrpc":"2.0","method":"work"})");

    std::promise<void> in_callback;
    std::promise<void> destroyed;
    auto gone = destroyed.get_future();
    auto before_it_returned = std::future_status::ready;
    dispatcher->when_idle([&] {
        in_callback.set_value();
        before_it_returned = gone.wait_for(std::chrono::milliseconds{200});
    });
    release.set_value();
    in_callback.get_future().wait();
    dispatcher.reset();
    destroyed.set_value();
    pool.reset(); // joined: the callback is over
    EXPECT_EQ(before_it_returned, std::future_status::timeout);
}

TEST(EngineDispatcher, RegisteringTwiceOrTheCancelMethodIsABug) {
    Harness h(Protocol::lsp);
    h.dispatcher.add_request("echo", echo_n);
    EXPECT_THROW(h.dispatcher.add_request("echo", echo_n), ulsp::core::InvariantError);
    EXPECT_THROW(h.dispatcher.add_notification("$/cancelRequest", [](const JsonValue&) {}),
                 ulsp::core::InvariantError);
}

} // namespace
