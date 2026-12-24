// `run_ahead`: work every later message of the session depends on. What arrives
// meanwhile waits in the session, on no worker, and keeps its order.
#include "../core/gate.hpp"
#include "engine/core/error.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "harness.hpp"

#include <gtest/gtest.h>

#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::rpc::ErrorCode;
using ulsp::rpc::Exec;
using ulsp::rpc::JsonValue;
using ulsp::rpc::MethodOptions;
using ulsp::rpc::Protocol;
using ulsp::rpc::RequestContext;
using ulsp::test::error_code;
using ulsp::test::Gate;
using ulsp::test::Harness;
using ulsp::test::Opener;
using ulsp::test::wait_limit;
using Steps = std::vector<std::string>;

/// A session with `ahead` (its work: held at the gate its name has, then recorded)
/// and `step` (recorded, in order: one serial), both named by `params.name`.
class EngineDispatcherAhead : public testing::Test {
protected:
    EngineDispatcherAhead() {
        h_.dispatcher.lifecycle().initialize_answered();
        h_.dispatcher.lifecycle().initialized();
        h_.dispatcher.add_notification(
            "ahead",
            [this](const JsonValue& params) {
                const std::string name(params.require("name").as_string());
                h_.dispatcher.run_ahead("ahead", [this, name] {
                    if (name == "held") {
                        gate_->enter();
                    } else if (name == "held too") {
                        second_gate_->enter();
                    }
                    record(name);
                    if (name == "failing") {
                        throw ulsp::core::ConfigError("test", "it fails", "nothing");
                    }
                });
            },
            MethodOptions{Exec::io_thread, {}});
        h_.dispatcher.add_request(
            "step",
            [this](RequestContext& context) {
                record(std::string(context.params().require("name").as_string()));
                return context.out().null();
            },
            MethodOptions{Exec::worker, [](const JsonValue&) { return 1U; }});
    }

    void ahead(const std::string& name) {
        h_.send(R"({"jsonrpc":"2.0","method":"ahead","params":{"name":")" + name + R"("}})");
    }

    void step(int id) {
        h_.send(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) +
                R"(,"method":"step","params":{"name":")" + std::to_string(id) + R"("}})");
    }

    void record(std::string name) {
        const std::scoped_lock lock(mutex_);
        steps_.push_back(std::move(name));
    }

    Steps steps() {
        const std::scoped_lock lock(mutex_);
        return steps_;
    }

    /// Whether a task given to the pool now is run while the gate is closed.
    /// The pool starts one queue's tasks in the order they came.
    bool a_worker_is_free() {
        const auto ran = std::make_shared<std::promise<void>>();
        auto done = ran->get_future();
        h_.pool.submit("", std::nullopt, [ran](const std::stop_token&) { ran->set_value(); });
        return done.wait_for(wait_limit) == std::future_status::ready;
    }

    std::mutex mutex_;
    Steps steps_;
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
    std::shared_ptr<Gate> second_gate_ = std::make_shared<Gate>();
    Harness h_{Protocol::lsp}; // drained before what its handlers use
    Opener opener_{gate_};
    Opener second_opener_{second_gate_};
};

TEST_F(EngineDispatcherAhead, WhatArrivesMeanwhileWaitsOnNoWorkerAndKeepsItsOrder) {
    ahead("held");
    ASSERT_TRUE(gate_->holds(1, wait_limit));
    for (int id = 1; id <= 8; ++id) { // more than there are workers
        step(id);
    }
    EXPECT_TRUE(a_worker_is_free());
    EXPECT_EQ(steps(), Steps{}) << "a message started before the work it depends on was done";
    EXPECT_EQ(h_.dispatcher.pending(), 9U);
    gate_->open();
    h_.settle();
    EXPECT_EQ(steps(), (Steps{"held", "1", "2", "3", "4", "5", "6", "7", "8"}));
}

TEST_F(EngineDispatcherAhead, OneThatWaitedHoldsWhatCameAfterItInTurn) {
    ahead("held");
    ASSERT_TRUE(gate_->holds(1, wait_limit));
    step(1);
    ahead("held too");
    step(2);
    step(3);
    gate_->open();
    ASSERT_TRUE(second_gate_->holds(1, wait_limit));
    EXPECT_FALSE(h_.out.wait_for(1).empty()); // `1`: sent before it, so not held by it
    EXPECT_TRUE(a_worker_is_free());
    EXPECT_EQ(steps(), (Steps{"held", "1"}));
    second_gate_->open();
    h_.settle();
    EXPECT_EQ(steps(), (Steps{"held", "1", "held too", "2", "3"}));
    step(4); // nothing runs ahead any more
    h_.settle();
    EXPECT_EQ(steps().back(), "4");
}

TEST_F(EngineDispatcherAhead, ItsFailureIsItsOwn) {
    ahead("failing");
    step(1);
    EXPECT_EQ(error_code(h_.out.wait_for(1)[0]), 0);
    h_.settle();
    EXPECT_EQ(steps(), (Steps{"failing", "1"}));
}

TEST_F(EngineDispatcherAhead, ARequestCancelledWhileItWaitsNeverStarts) {
    ahead("held");
    ASSERT_TRUE(gate_->holds(1, wait_limit));
    step(1);
    h_.send(R"({"jsonrpc":"2.0","method":"$/cancelRequest","params":{"id":1}})");
    gate_->open();
    EXPECT_EQ(error_code(h_.out.wait_for(1)[0]), static_cast<int>(ErrorCode::request_cancelled));
    h_.settle();
    EXPECT_EQ(steps(), Steps{"held"});
}

TEST_F(EngineDispatcherAhead, TheSessionIsIdleOnlyOnceWhatWaitedIsDone) {
    ahead("held");
    ASSERT_TRUE(gate_->holds(1, wait_limit));
    step(1);
    std::promise<Steps> idle;
    auto at_idle = idle.get_future();
    h_.dispatcher.when_idle([&] { idle.set_value(steps()); });
    gate_->open();
    ASSERT_EQ(at_idle.wait_for(wait_limit), std::future_status::ready);
    EXPECT_EQ(at_idle.get(), (Steps{"held", "1"}));
}

} // namespace
