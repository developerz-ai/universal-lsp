// What reads the state other messages write (LSP: the open documents) starts after those
// that came before it, and waits for them on no worker (message_order_test.cpp has the
// rules); and when the id of a request is free again.
#include "../core/gate.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "harness.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::rpc::Exec;
using ulsp::rpc::JsonValue;
using ulsp::rpc::MethodOptions;
using ulsp::rpc::Protocol;
using ulsp::rpc::RequestContext;
using ulsp::rpc::Shared;
using ulsp::test::error_code;
using ulsp::test::Gate;
using ulsp::test::Harness;
using ulsp::test::Opener;
using ulsp::test::wait_limit;
using Steps = std::vector<std::string>;

void make_running(ulsp::rpc::Dispatcher& dispatcher) {
    dispatcher.lifecycle().initialize_answered();
    dispatcher.lifecycle().initialized();
}

/// A session with `write` (held at the gate when its name is `held`) and `read`, each
/// about the document `doc`, recorded by `name`.
class EngineDispatcherShared : public testing::Test {
protected:
    EngineDispatcherShared() {
        make_running(h_.dispatcher);
        const auto document = [](const JsonValue& params) {
            return std::optional(params.require("doc").as_uint32());
        };
        h_.dispatcher.add_notification(
            "write",
            [this](const JsonValue& params) {
                const std::string name(params.require("name").as_string());
                if (name == "held") {
                    gate_->enter();
                }
                record(name);
            },
            MethodOptions{Exec::worker, document, Shared::writes});
        h_.dispatcher.add_request(
            "read",
            [this](RequestContext& context) {
                record(std::string(context.params().require("name").as_string()));
                return context.out().null();
            },
            MethodOptions{Exec::worker, document, Shared::reads});
    }

    static std::string params(const std::string& name, int doc) {
        return R"("params":{"name":")" + name + R"(","doc":)" + std::to_string(doc) + "}}";
    }

    void write(const std::string& name, int doc) {
        h_.send(R"({"jsonrpc":"2.0","method":"write",)" + params(name, doc));
    }

    void read(int id, int doc) {
        h_.send(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":"read",)" +
                params("read " + std::to_string(id), doc));
    }

    void record(std::string name) {
        const std::scoped_lock lock(mutex_);
        steps_.push_back(std::move(name));
    }

    Steps steps() {
        const std::scoped_lock lock(mutex_);
        return steps_;
    }

    /// Whether the pool runs a task it is given now while the gate is closed. It takes
    /// one queue's tasks in the order they came: what was given to it before, has run.
    bool a_worker_is_free() {
        const auto ran = std::make_shared<std::promise<void>>();
        auto done = ran->get_future();
        h_.pool.submit("", std::nullopt, [ran](const std::stop_token&) { ran->set_value(); });
        return done.wait_for(wait_limit) == std::future_status::ready;
    }

    std::mutex mutex_;
    Steps steps_;
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
    Harness h_{Protocol::lsp}; // drained before what its handlers use
    Opener opener_{gate_};
};

TEST_F(EngineDispatcherShared, AReadWaitsOnNoWorkerForTheWritesBeforeIt) {
    write("held", 2);
    ASSERT_TRUE(gate_->holds(1, wait_limit));
    for (int id = 1; id <= 8; ++id) { // more than there are workers
        read(id, 1);
    }
    write("after", 1); // of the text the reads are about
    write("elsewhere", 3);
    EXPECT_TRUE(a_worker_is_free());
    EXPECT_EQ(steps(), Steps{"elsewhere"}) << "a read started beside a write sent before it";
    EXPECT_EQ(h_.dispatcher.pending(), 10U);
    gate_->open();
    h_.settle();
    Steps all = steps();
    EXPECT_EQ(all.back(), "after") << "it changed the text of the requests before it";
    all.erase(all.begin(), all.begin() + 2); // "elsewhere", "held"
    EXPECT_EQ(all, (Steps{"read 1", "read 2", "read 3", "read 4", "read 5", "read 6", "read 7",
                          "read 8", "after"}));
}

// The client has the answer before the worker is back from sending it: from then on the
// id is the client's to use.
TEST(EngineDispatcherIds, AnIdIsFreeOnceItsAnswerIsSent) {
    ulsp::core::FakeClock clock;
    ulsp::core::Logger log(ulsp::test::quiet_log(), clock);
    ulsp::test::CollectingSink out;
    const auto gate = std::make_shared<Gate>();
    ulsp::core::InteractivePool pool(4);
    std::atomic<bool> first{true};
    const auto record = out.sink();
    ulsp::rpc::Dispatcher dispatcher(
        Protocol::lsp, pool,
        [&](std::string body) {
            record(std::move(body));
            if (first.exchange(false)) {
                gate->enter();
            }
        },
        log);
    const Opener opener(gate);
    make_running(dispatcher);
    dispatcher.add_request("ask", [](RequestContext& context) { return context.out().null(); });
    const std::string ask = R"({"jsonrpc":"2.0","id":7,"method":"ask"})";
    dispatcher.receive(ask);
    ASSERT_TRUE(gate->holds(1, wait_limit));
    dispatcher.receive(ask);
    const auto answers = out.wait_for(2);
    ASSERT_EQ(answers.size(), 2U);
    EXPECT_EQ(error_code(answers[1]), 0) << answers[1];
}

} // namespace
