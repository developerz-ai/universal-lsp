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
#include <csignal>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using namespace ulsp;

/// As the daemon, a runner and a shim have it: a write to a client that has left is an error, and
/// no signal that ends the process.
class IgnoredSigpipe {
public:
#if defined(_WIN32)
    IgnoredSigpipe() = default;
    ~IgnoredSigpipe() = default;
#else
    IgnoredSigpipe() : before_(::signal(SIGPIPE, SIG_IGN)) {}

    ~IgnoredSigpipe() { ::signal(SIGPIPE, before_); }
#endif
    IgnoredSigpipe(const IgnoredSigpipe&) = delete;
    IgnoredSigpipe& operator=(const IgnoredSigpipe&) = delete;
    IgnoredSigpipe(IgnoredSigpipe&&) = delete;
    IgnoredSigpipe& operator=(IgnoredSigpipe&&) = delete;

private:
#if !defined(_WIN32)
    void (*before_)(int);
#endif
};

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

    std::string logged() const {
        std::stringstream lines;
        lines << std::ifstream(scratch_.path() / "log").rdbuf();
        return lines.str();
    }

    IgnoredSigpipe sigpipe_;
    test::EndpointDir scratch_;
    core::FakeClock clock_;
    core::Logger log_{{.file = scratch_.path() / "log"}, clock_};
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

/// A client that asks and does not read: the answers wait up to a limit, then its
/// questions do. Once it reads, it gets every answer, in order.
TEST_F(StreamConnectionTest, APeerThatDoesNotReadIsReadNoFurtherAndLosesNothing) {
    constexpr int questions = 1300;
    constexpr std::size_t answer = std::size_t{64} << 10; // 80 MB if all of them waited
    int asked = 0;
    start(
        [&](std::string_view body) {
            ++asked;
            connection_->send(std::string(body) + std::string(answer, '.'));
        },
        [this] { connection_->close(); });
    std::string all;
    for (int i = 0; i < questions; ++i) {
        all += std::to_string(10'000 + i) + "\n";
    }
    ASSERT_TRUE(daemon::write_all(client_.get(), all)); // fits a socket's buffer, 8 KB on macOS
    daemon::close_write(client_.get());
    while (io_.poll_one() != 0) { // until nothing can go on
    }
    const auto limit = static_cast<int>(transport::max_unsent / answer);
    EXPECT_GT(asked, limit / 2);
    EXPECT_LE(asked, limit + 64) << "what the socket took, and one message over";

    const std::jthread serving([this] { io_.run(); });
    const std::string answers = everything();
    EXPECT_EQ(asked, questions);
    ASSERT_EQ(answers.size(), questions * (answer + 6));
    for (int i = 0; i < questions; ++i) {
        const auto at = static_cast<std::size_t>(i) * (answer + 6);
        ASSERT_EQ(answers.substr(at, 5), std::to_string(10'000 + i));
    }
}

TEST_F(StreamConnectionTest, AnAnswerOverTheLimitStillGoesOut) {
    start([this](
              std::string_view) { connection_->send(std::string(transport::max_unsent + 1, 'x')); },
          [this] { connection_->close(); });
    ASSERT_TRUE(daemon::write_all(client_.get(), "1\n2\n"));
    daemon::close_write(client_.get());
    const std::jthread serving([this] { io_.run(); });
    EXPECT_EQ(everything().size(), 2 * (transport::max_unsent + 2));
}

// Each agent that is closed leaves like this: a warning for each is what hides the others.
TEST_F(StreamConnectionTest, AClientThatLeavesIsNoWarning) {
    start([](std::string_view) {}, [] {});
    client_ = daemon::OwnedHandle{};
    while (!closed_) {
        connection_->send(std::string(4096, 'x'));
        io_.run_one();
    }
    EXPECT_EQ(logged(), "");
}

// Closed with an answer it never read, it resets the stream, and it is the next read that fails.
TEST_F(StreamConnectionTest, NorIsOneThatLeavesAnAnswerUnread) {
    start([](std::string_view) {}, [this] { connection_->close(); });
    connection_->send("an answer");
    io_.poll();
    client_ = daemon::OwnedHandle{};
    while (!closed_) {
        io_.run_one();
    }
    EXPECT_EQ(logged(), "");
}

TEST_F(StreamConnectionTest, HeldByItsOwnerItReadsOnWhenResumed) {
    bool full = false;
    std::string seen;
    connection_->hold_while([&] { return full; });
    start(
        [&](std::string_view body) {
            seen += body;
            full = true;
        },
        [this] { connection_->close(); });
    ASSERT_TRUE(daemon::write_all(client_.get(), "a\nb\n"));
    daemon::close_write(client_.get());
    while (seen.empty()) {
        io_.run_one();
    }
    io_.poll();
    EXPECT_EQ(seen, "a");
    connection_->resume(); // still full
    io_.poll();
    EXPECT_EQ(seen, "a");
    full = false;
    connection_->resume();
    while (seen.size() < 2) {
        io_.run_one();
    }
    EXPECT_EQ(seen, "ab");
    EXPECT_FALSE(closed_);
    full = false;
    connection_->resume();
    io_.run();
    EXPECT_TRUE(closed_) << "the end of the input came behind the last message";
}

} // namespace
