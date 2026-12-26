// The shim's pump over real streams, in this process: the test is the client at one end and
// each daemon at the other. What it passes on is relay_test.cpp's; here is who waits for
// whom, and what is closed when. POSIX pipes and sockets: the pump is one path, and what
// Windows has beneath it runs under session_survival_test.cpp.
#include "daemon/pump.hpp"
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/rpc/json.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstddef>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
using core::UniqueFd;

constexpr auto limit = 30s;

const std::string initialize =
    R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})";
const std::string initialized = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";

std::string ask(int id, const std::string& query = "q") {
    return R"({"jsonrpc":"2.0","id":)" + std::to_string(id) +
           R"(,"method":"tools/call","params":{"name":"search","arguments":{"query":")" + query +
           R"("}}})";
}

std::string answer(int id, const std::string& text = "a") {
    return R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"result":{"text":")" + text +
           R"("}})";
}

/// One end of a stream.
class End {
public:
    explicit End(int fd = -1) : fd_(fd) {}

    void say(const std::string& line) const { say_raw(line + "\n"); }

    void say_raw(const std::string& bytes) const {
        EXPECT_TRUE(daemon::write_all(fd_.get(), bytes)) << bytes.substr(0, 80);
    }

    /// The next line; "" at the end of the stream, or with a failure when nothing comes.
    std::string hear() {
        for (std::size_t looked = 0;;) {
            if (const auto eol = heard_.find('\n', looked); eol != std::string::npos) {
                std::string line = heard_.substr(0, eol);
                heard_.erase(0, eol + 1);
                return line;
            }
            looked = heard_.size();
            pollfd waiting{fd_.get(), POLLIN, 0};
            if (::poll(&waiting, 1, static_cast<int>(std::chrono::milliseconds(limit).count())) !=
                1) {
                ADD_FAILURE() << "nothing comes";
                return "";
            }
            std::array<char, 65536> more{};
            const std::size_t got = daemon::read_some(fd_.get(), more);
            if (got == 0) {
                return "";
            }
            heard_.append(more.data(), got);
        }
    }

    int fd() const { return fd_.get(); }

    void close() { fd_ = UniqueFd(); }

private:
    UniqueFd fd_;
    std::string heard_;
};

class Pump : public testing::Test {
protected:
    Pump() {
        std::array<int, 2> in{};
        std::array<int, 2> out{};
        EXPECT_EQ(::pipe(in.data()), 0);
        EXPECT_EQ(::pipe(out.data()), 0);
        shim_in_ = UniqueFd(in[0]);
        asks_ = End(in[1]);
        hears_ = End(out[0]);
        shim_out_ = UniqueFd(out[1]);
    }

    ~Pump() override {
        {
            const std::scoped_lock lock(mutex_);
            over_ = true;
            came_.reset();
        }
        asks_.close();
        daemon_.close();
        hears_.close();
        if (result_.valid()) {
            EXPECT_EQ(result_.wait_for(limit), std::future_status::ready) << "the pump hangs";
        }
        ::signal(SIGPIPE, sigpipe_);
    }

    Pump(const Pump&) = delete;
    Pump& operator=(const Pump&) = delete;
    Pump(Pump&&) = delete;
    Pump& operator=(Pump&&) = delete;

    /// Another daemon, for `next_daemon`. The shim's end of the stream to it. None comes after
    /// the test: a shim that is still owed an answer would wait for it.
    daemon::OwnedHandle connect() {
        const std::scoped_lock lock(mutex_);
        if (over_) {
            throw core::IoError("pump test", "no daemon after the test", "none");
        }
        std::array<int, 2> ends{};
        EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends.data()), 0);
        came_.emplace(ends[1]);
        changed_.notify_all();
        return daemon::OwnedHandle(ends[0]);
    }

    /// `daemon_` is the end of the next one that the shim connects to; false when none comes.
    bool next_daemon(std::chrono::milliseconds patience = limit) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, patience, [this] { return came_.has_value(); });
        if (!came_) {
            return false;
        }
        daemon_ = std::move(*came_);
        came_.reset();
        return true;
    }

    void start(rpc::Protocol protocol = rpc::Protocol::mcp) {
        auto stream = connect();
        EXPECT_TRUE(next_daemon());
        first_stream_ = stream.get();
        result_ =
            std::async(std::launch::async, [this, protocol, stream = std::move(stream)]() mutable {
                daemon::Relay relay(protocol);
                daemon::ClientEnds client(shim_in_.get(), shim_out_.get());
                return daemon::carry(relay, client, std::move(stream), [this] {
                    ++reconnects_;
                    if (on_reconnect_) {
                        on_reconnect_();
                    }
                    return connect();
                });
            });
    }

    /// Closes the daemon's end; returns once the shim has another daemon.
    void replace_daemon() {
        daemon_.close();
        ASSERT_TRUE(next_daemon()) << "nobody reconnects";
    }

    /// Past the handshake, both sides.
    void begin() {
        start();
        asks_.say(initialize);
        EXPECT_EQ(daemon_.hear(), initialize);
        daemon_.say(R"({"jsonrpc":"2.0","id":0,"result":{"protocolVersion":"2025-06-18"}})");
        EXPECT_NE(hears_.hear(), "");
        asks_.say(initialized);
        EXPECT_EQ(daemon_.hear(), initialized);
    }

    /// The next daemon is told how the session began, and answers.
    void welcome_again() {
        const std::string line = daemon_.hear();
        const auto doc = rpc::JsonDoc::parse(line);
        EXPECT_EQ(doc.root().require("method").as_string(), "initialize") << line;
        daemon_.say(R"({"jsonrpc":"2.0","id":")" +
                    std::string(doc.root().require("id").as_string()) +
                    R"(","result":{"protocolVersion":"2025-06-18"}})");
        EXPECT_EQ(daemon_.hear(), initialized);
    }

    std::optional<int> result() {
        if (result_.wait_for(limit) != std::future_status::ready) {
            ADD_FAILURE() << "the pump does not end";
            return -1;
        }
        return result_.get();
    }

    void (*const sigpipe_)(int) = ::signal(SIGPIPE, SIG_IGN); // as run_shim() has it
    UniqueFd shim_in_;
    UniqueFd shim_out_;
    End asks_; // the client's ends
    End hears_;
    End daemon_; // the last daemon's
    int first_stream_ = -1;
    std::atomic<int> reconnects_{0};
    std::function<void()> on_reconnect_; // set before `start`
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<End> came_;
    bool over_ = false;
    std::future<std::optional<int>> result_;
};

TEST_F(Pump, ACallInFlightIsAnsweredByTheNextDaemon) {
    begin();
    asks_.say(ask(1));
    EXPECT_EQ(daemon_.hear(), ask(1));
    daemon_.say_raw(answer(1).substr(0, 20)); // it dies in the middle of a line
    replace_daemon();
    welcome_again();
    EXPECT_EQ(daemon_.hear(), ask(1));
    daemon_.say(answer(1));
    EXPECT_EQ(hears_.hear(), answer(1)) << "and nothing before it";
    asks_.say(ask(2));
    EXPECT_EQ(daemon_.hear(), ask(2)) << "the session goes on";
}

// A session nobody uses starts no daemon: one that crashes as it loads the workspace would be
// started again for ever.
TEST_F(Pump, NoDaemonIsLookedForUntilTheClientWantsOne) {
    begin();
    daemon_.close();
    asks_.say(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":9}})");
    EXPECT_FALSE(next_daemon(50ms));
    asks_.say(ask(1));
    ASSERT_TRUE(next_daemon());
    welcome_again();
    EXPECT_EQ(daemon_.hear(), ask(1));
    EXPECT_EQ(reconnects_, 1);
}

TEST_F(Pump, ARequestThatEndsEveryDaemonEndsTwo) {
    begin();
    asks_.say(ask(1));
    EXPECT_EQ(daemon_.hear(), ask(1));
    replace_daemon();
    welcome_again();
    EXPECT_EQ(daemon_.hear(), ask(1));
    daemon_.close();
    const std::string told = hears_.hear();
    EXPECT_NE(told.find(R"("isError":true)"), std::string::npos) << told;
    EXPECT_NE(told.find(R"("id":1,)"), std::string::npos) << told;
    asks_.say(ask(2));
    ASSERT_TRUE(next_daemon());
    welcome_again();
    EXPECT_EQ(daemon_.hear(), ask(2)) << "and not the first";
    EXPECT_EQ(reconnects_, 2);
}

// EPIPE comes before the end of the stream is read: the daemon's last answer is still to
// come, and the client's input is as open as before.
TEST_F(Pump, AWriteThatFailsFirstIsADaemonThatGoes) {
    begin();
    asks_.say(ask(1));
    EXPECT_EQ(daemon_.hear(), ask(1));
    ASSERT_EQ(::shutdown(daemon_.fd(), SHUT_RD), 0);
    asks_.say(ask(2)); // its write fails
    daemon_.say(answer(1));
    EXPECT_EQ(hears_.hear(), answer(1));
    replace_daemon();
    welcome_again();
    EXPECT_EQ(daemon_.hear(), ask(2));
    daemon_.say(answer(2));
    EXPECT_EQ(hears_.hear(), answer(2));
}

// Closed twice, the number of the first stream may have become somebody else's.
TEST_F(Pump, ClosesTheStreamOfADeadDaemonOnce) {
    UniqueFd somebody_elses;
    on_reconnect_ = [&] { somebody_elses = UniqueFd(::open("/dev/null", O_RDONLY | O_CLOEXEC)); };
    begin();
    asks_.say(ask(1));
    replace_daemon();
    ASSERT_EQ(somebody_elses.get(), first_stream_) << "closed before the next is opened";
    welcome_again();
    EXPECT_EQ(daemon_.hear(), ask(1));
    daemon_.say_raw(daemon::encode_ending(0));
    daemon_.close();
    EXPECT_EQ(result(), 0);
    EXPECT_NE(::fcntl(somebody_elses.get(), F_GETFD), -1) << "closed by the pump";
    EXPECT_TRUE(somebody_elses.close());
}

// Each side is in the middle of more than the kernel holds for it, and reads only then.
// A daemon whose answers wait reads no further (transport::max_unsent). A shim that waited for it
// to read, and not for what it says, would wait for ever.
class PumpTakesAnswers : public Pump, public testing::WithParamInterface<rpc::Protocol> {};

TEST_P(PumpTakesAnswers, WhileTheDaemonTakesNoQuestions) {
    const std::string big(std::size_t{4} << 20U, 'x'); // over every buffer on the way
    start(GetParam());
    daemon::limit_waits(daemon_.fd(), limit); // a failure ends, too
    const std::jthread asking([&] { asks_.say(ask(1, big)); });
    std::string heard;
    std::jthread hearing([&] { heard = hears_.hear(); });
    daemon_.say(answer(2, big));
    hearing.join();
    EXPECT_TRUE(heard == answer(2, big)) << heard.size();
    EXPECT_TRUE(daemon_.hear() == ask(1, big));
}

INSTANTIATE_TEST_SUITE_P(Of, PumpTakesAnswers,
                         testing::Values(rpc::Protocol::mcp, rpc::Protocol::lsp),
                         [](const auto& of) { return std::string(rpc::to_string(of.param)); });

TEST_F(Pump, BothSidesMayTalkAtOnce) {
    begin();
    const std::string big(std::size_t{1} << 20U, 'x');
    asks_.say(ask(1));
    EXPECT_EQ(daemon_.hear(), ask(1));
    std::jthread daemon([&] {
        daemon_.say(answer(1, big));
        EXPECT_TRUE(daemon_.hear() == ask(2, big));
        daemon_.say(answer(2));
    });
    asks_.say(ask(2, big));
    EXPECT_TRUE(hears_.hear() == answer(1, big));
    EXPECT_EQ(hears_.hear(), answer(2));
}

TEST_F(Pump, AClientThatOnlyWaitsForItsAnswerGetsIt) {
    begin();
    asks_.say(ask(1));
    asks_.close();
    EXPECT_EQ(daemon_.hear(), ask(1));
    EXPECT_EQ(daemon_.hear(), "") << "the daemon is told that nothing more comes";
    replace_daemon();
    welcome_again();
    EXPECT_EQ(daemon_.hear(), ask(1));
    EXPECT_EQ(daemon_.hear(), "") << "and so is the next";
    daemon_.say(answer(1));
    daemon_.say_raw(daemon::encode_ending(0));
    daemon_.close();
    EXPECT_EQ(hears_.hear(), answer(1));
    EXPECT_EQ(result(), 0);
}

TEST_F(Pump, WithNothingOwedAnEndedInputEndsTheSession) {
    begin();
    asks_.close();
    EXPECT_EQ(daemon_.hear(), "");
    daemon_.close();
    EXPECT_EQ(result(), 0);
    EXPECT_EQ(reconnects_, 0);
}

TEST_F(Pump, WhenNoDaemonTakesTheSessionEverybodyIsTold) {
    on_reconnect_ = [] { throw core::IoError("daemon shim", "no daemon", "restart the client"); };
    begin();
    asks_.say(ask(1));
    EXPECT_EQ(daemon_.hear(), ask(1));
    daemon_.close();
    const std::string told = hears_.hear();
    EXPECT_NE(told.find(R"("isError":true)"), std::string::npos) << told;
    EXPECT_NE(told.find("cause: no daemon"), std::string::npos) << told;
    ASSERT_EQ(result_.wait_for(limit), std::future_status::ready);
    EXPECT_THROW(result_.get(), core::IoError);
}

TEST_F(Pump, TheDaemonsWordEndsTheSession) {
    begin();
    asks_.say(ask(1)); // whatever is still in flight
    EXPECT_EQ(daemon_.hear(), ask(1));
    daemon_.say_raw(answer(1) + "\n" + daemon::encode_ending(3));
    daemon_.close();
    EXPECT_EQ(hears_.hear(), answer(1));
    EXPECT_EQ(result(), 3);
    EXPECT_EQ(reconnects_, 0);
}

TEST_F(Pump, AClientThatReadsNoMoreIsGone) {
    begin();
    hears_.close();
    asks_.say(ask(1));
    EXPECT_EQ(daemon_.hear(), ask(1));
    daemon_.say(answer(1));
    EXPECT_EQ(result(), 1);
}

TEST_F(Pump, AnEditorsSessionEndsWithItsDaemon) {
    start(rpc::Protocol::lsp);
    asks_.say_raw("Content-Length: 9\r\n\r\n");
    EXPECT_EQ(daemon_.hear(), "Content-Length: 9\r");
    daemon_.say_raw("half");
    daemon_.close();
    EXPECT_EQ(result(), std::nullopt);
    EXPECT_EQ(reconnects_, 0);
}

} // namespace
