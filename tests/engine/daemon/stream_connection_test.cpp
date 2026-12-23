// One framed connection (transport::StreamConnection) over the local stream the daemon
// serves on: how it ends when a message, or its client, does not go along.
#include "daemon/socket.hpp"
#include "endpoint_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"
#include "transport/stream_connection.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using namespace ulsp;

class StreamConnectionTest : public testing::Test {
protected:
    StreamConnectionTest() : listener_(io_, scratch_.path() / "daemon.sock") {
        listener_.start([this](transport::NativeStream stream) {
            connection_.emplace(io_, std::move(stream), transport::Framing::newline, log_);
            listener_.close();
        });
        client_ = daemon::connect_local(scratch_.path() / "daemon.sock").value();
        daemon::limit_waits(client_.get(), std::chrono::seconds{30}); // a failure ends, too
        while (!connection_) {
            io_.run_one();
        }
    }

    void start(const transport::StreamConnection::MessageFn& on_message,
               const std::function<void()>& on_input_end) {
        connection_->start(on_message, on_input_end, [this] { closed_ = true; });
    }

    /// What the client reads until its stream ends.
    std::string everything() const {
        std::string all;
        std::array<char, 4096> more{};
        while (const auto size = daemon::read_some(client_.get(), more)) {
            all.append(more.data(), size);
        }
        return all;
    }

    test::EndpointDir scratch_;
    core::FakeClock clock_;
    core::Logger log_{{}, clock_};
    asio::io_context io_;
    daemon::Listener listener_;
    std::optional<transport::StreamConnection> connection_;
    daemon::OwnedHandle client_;
    bool closed_ = false;
};

// Whatever it threw: the loop is every session's, and this one would never be read again.
TEST_F(StreamConnectionTest, AMessageThatThrowsEndsItsOwnInput) {
    int messages = 0;
    start(
        [&](std::string_view) {
            ++messages;
            throw std::runtime_error("no thread for it");
        },
        [this] { connection_->close("over"); });
    ASSERT_TRUE(daemon::write_all(client_.get(), "one\ntwo\n"));
    EXPECT_NO_THROW(io_.run());
    EXPECT_EQ(messages, 1);
    EXPECT_TRUE(closed_);
    EXPECT_TRUE(connection_->protocol_failed());
    EXPECT_EQ(everything(), "over");
}

TEST_F(StreamConnectionTest, TheLastWordComesOnceAndAfterEverythingSent) {
    start([](std::string_view) {}, [] {});
    connection_->send(std::string(1U << 20U, 'x'));
    connection_->close("last");
    connection_->close("too late");
    connection_->send("y");
    const std::jthread serving([this] { io_.run(); });
    const std::string all = everything();
    EXPECT_EQ(all.size(), (1U << 20U) + std::string_view("\ny\nlast").size());
    EXPECT_TRUE(all.ends_with("x\ny\nlast")) << all.substr(all.size() - 20);
}

TEST_F(StreamConnectionTest, AbortedItWaitsForNoReader) {
    start([](std::string_view) {}, [] {});
    connection_->send(std::string(4U << 20U, 'x')); // larger than any socket buffer
    connection_->close("last");
    connection_->abort();
    io_.run(); // to its end, with the client's stream open and unread
    EXPECT_TRUE(closed_);
    EXPECT_FALSE(everything().ends_with("last"));
}

} // namespace
