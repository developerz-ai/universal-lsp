// Drives a Dispatcher in-process: messages in through `receive`, everything
// the session sends collected in order. Waits are on condition variables and
// the dispatcher's idle callback, never on sleep (docs/standards/testing.md).
#ifndef ULSP_TESTS_ENGINE_RPC_HARNESS_HPP
#define ULSP_TESTS_ENGINE_RPC_HARNESS_HPP

#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/rpc/json.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <future>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::test {

/// A hung test must fail, not stall the suite; generous enough that a loaded
/// machine never trips it.
inline constexpr auto wait_limit = std::chrono::seconds{30};

class CollectingSink {
public:
    rpc::Sink sink() {
        return [this](std::string body) {
            {
                const std::scoped_lock lock(mutex_);
                messages_.push_back(std::move(body));
            }
            arrived_.notify_all();
        };
    }

    /// The first `count` messages, once that many arrived.
    std::vector<std::string> wait_for(std::size_t count) {
        std::unique_lock lock(mutex_);
        const bool arrived =
            arrived_.wait_for(lock, wait_limit, [&] { return messages_.size() >= count; });
        EXPECT_TRUE(arrived) << "waited for " << count << " messages, got " << messages_.size();
        return messages_;
    }

    std::vector<std::string> all() {
        const std::scoped_lock lock(mutex_);
        return messages_;
    }

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<std::string> messages_;
};

inline core::LogConfig quiet_log() {
    core::LogConfig config;
    config.min_level = core::LogLevel::error;
    return config;
}

/// Pool, sink and dispatcher for one session. Declare a front-end (LspServer,
/// McpServer) after the harness so it is destroyed — and drains — first.
struct Harness {
    explicit Harness(rpc::Protocol protocol, std::size_t threads = 4)
        : pool(threads), dispatcher(protocol, pool, out.sink(), log) {}

    void send(std::string_view json) { dispatcher.receive(json); }

    /// Blocks until nothing is queued or running.
    void settle() {
        std::promise<void> idle;
        auto done = idle.get_future();
        dispatcher.when_idle([&idle] { idle.set_value(); });
        ASSERT_EQ(done.wait_for(wait_limit), std::future_status::ready);
    }

    core::FakeClock clock;
    core::Logger log{quiet_log(), clock};
    core::InteractivePool pool;
    CollectingSink out;
    rpc::Dispatcher dispatcher;
};

inline rpc::JsonDoc parse(const std::string& json) {
    return rpc::JsonDoc::parse(json);
}

/// `error.code` of a response, or 0 when it is a result.
inline std::int64_t error_code(const std::string& response) {
    const rpc::JsonDoc doc = parse(response);
    const rpc::JsonValue error = doc.root().field("error");
    return error.present() ? error.require("code").as_int() : 0;
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_RPC_HARNESS_HPP
