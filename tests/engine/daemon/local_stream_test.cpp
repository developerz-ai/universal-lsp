#include "daemon/control_response.hpp"
#include "daemon/shim.hpp"
#include "daemon/socket.hpp"
#include "endpoint_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/error.hpp"
#include "engine/core/log.hpp"
#include "engine/daemon/protocol.hpp"

#if defined(_WIN32)
#include "transport/windows_stream_io.hpp"
#endif

#include <asio/post.hpp>
#include <gtest/gtest.h>

#if !defined(_WIN32)
#include "process.hpp"

#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#endif

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

namespace {

using namespace ulsp;

#if defined(_WIN32)
TEST(LocalStream, AClientConnectedBeforeTheAcceptIsDeliveredOnce) {
    const test::EndpointDir scratch;
    const auto path = scratch.path() / "daemon.sock";
    asio::io_context io;
    daemon::Listener listener(io, path);
    auto client = daemon::connect_local(path);
    ASSERT_TRUE(client);

    int delivered = 0;
    listener.start([&](transport::NativeStream) {
        ++delivered;
        listener.close();
    });
    io.run();
    EXPECT_EQ(delivered, 1);
}

TEST(LocalStream, SynchronousStdioUsesTheLiveFilePosition) {
    const test::TempDir scratch;
    const auto path = scratch.path() / "stdout";
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                      CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(file, INVALID_HANDLE_VALUE);
    const transport::WindowsStreamIo::Handle owned(file);
    transport::WindowsStreamIo output(file);

    DWORD count = 0;
    ASSERT_TRUE(::WriteFile(file, "first", 5, &count, nullptr));
    ASSERT_EQ(count, 5U);
    ASSERT_EQ(output.write("second"), 6U);

    ASSERT_TRUE(::SetFilePointerEx(file, {}, nullptr, FILE_BEGIN));
    char contents[16]{};
    ASSERT_TRUE(::ReadFile(file, contents, sizeof(contents), &count, nullptr));
    EXPECT_EQ(std::string_view(contents, count), "firstsecond");
}

TEST(LocalStream, OverlappedStdioAdvancesItsFileOffsets) {
    const test::TempDir scratch;
    const auto path = scratch.path() / "stdout";
    {
        const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        ASSERT_NE(file, INVALID_HANDLE_VALUE);
        transport::WindowsStreamIo output(transport::WindowsStreamIo::Handle{file});
        ASSERT_EQ(output.write("first"), 5U);
        ASSERT_EQ(output.write("second"), 6U);
    }
    const HANDLE file =
        ::CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    ASSERT_NE(file, INVALID_HANDLE_VALUE);
    const transport::WindowsStreamIo::Handle owned(file);
    DWORD count = 0;
    char contents[16]{};
    ASSERT_TRUE(::ReadFile(file, contents, sizeof(contents), &count, nullptr));
    EXPECT_EQ(std::string_view(contents, count), "firstsecond");
}

TEST(LocalStream, AFullStdoutPipeTimesOutWithItsReaderStillOpen) {
    using namespace std::chrono_literals;
    HANDLE reader = nullptr;
    HANDLE writer = nullptr;
    ASSERT_TRUE(::CreatePipe(&reader, &writer, nullptr, 1024));
    const transport::WindowsStreamIo::Handle owned_reader(reader);
    const transport::WindowsStreamIo::Handle owned_writer(writer);

    transport::WindowsOutputWriter output(writer, 200ms);
    ASSERT_TRUE(output.write("fits in the pipe"));
    EXPECT_FALSE(output.write(std::string(1U << 20U, 'x')));
    EXPECT_FALSE(output.write("already stopped"));
}
#endif

#if !defined(_WIN32)
/// No descriptor can be opened while one lives. The limit is the process's, so it
/// goes back however the scope is left: a failed assertion that kept it would fail
/// every test after it in this binary, and with somebody else's name on it.
class NoDescriptorsLeft {
public:
    explicit NoDescriptorsLeft(int open) {
        const int lowest_free = ::dup(open);
        if (lowest_free < 0 || ::close(lowest_free) != 0 ||
            ::getrlimit(RLIMIT_NOFILE, &before_) != 0) {
            throw std::system_error(errno, std::system_category(), "reading the limit");
        }
        const rlimit exhausted{static_cast<rlim_t>(lowest_free), before_.rlim_max};
        if (::setrlimit(RLIMIT_NOFILE, &exhausted) != 0) {
            throw std::system_error(errno, std::system_category(), "lowering the limit");
        }
    }

    ~NoDescriptorsLeft() { EXPECT_EQ(::setrlimit(RLIMIT_NOFILE, &before_), 0); }

    NoDescriptorsLeft(const NoDescriptorsLeft&) = delete;
    NoDescriptorsLeft& operator=(const NoDescriptorsLeft&) = delete;
    NoDescriptorsLeft(NoDescriptorsLeft&&) = delete;
    NoDescriptorsLeft& operator=(NoDescriptorsLeft&&) = delete;

private:
    rlimit before_{};
};

// Out of descriptors for a moment, the accept fails while its client stays
// queued. A listener that gave up there would leave a live daemon that holds
// the instance lock and answers nobody. macOS hangs up on that client instead
// (XNU's accept closes the connection it has no descriptor for), so what can be
// served there is the next one: the shim connects again when it is hung up on.
TEST(LocalStream, AFailedAcceptIsRetriedAndTheWaitingClientServed) {
    const test::EndpointDir scratch;
    const auto path = scratch.path() / "daemon.sock";
    asio::io_context io;
    daemon::Listener listener(io, path);
    const auto client = daemon::connect_local(path);
    ASSERT_TRUE(client);
    bool accepted = false;
    {
        const NoDescriptorsLeft exhausted(client->get());
        const int refused = ::dup(client->get());
        ASSERT_EQ(refused, -1) << "a descriptor was still to be had: nothing would be retried";
        ASSERT_EQ(errno, EMFILE);
        listener.start([&](transport::NativeStream) { accepted = true; }); // accepts at once
        io.run_one_for(std::chrono::seconds{10});
    }
    EXPECT_FALSE(accepted);
#if defined(__APPLE__)
    EXPECT_FALSE(daemon::read_line(client->get(), 1)); // hung up on, not left waiting
    const auto next = daemon::connect_local(path);
    ASSERT_TRUE(next);
#endif

    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (!accepted && !io.stopped() && std::chrono::steady_clock::now() < until) {
        io.run_one_until(until);
    }
    EXPECT_TRUE(accepted);
}
#endif

#if !defined(_WIN32)
TEST(LocalStream, TheDescriptorLimitComesBackWhateverLeavesTheScope) {
    rlimit before{};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &before), 0);
    const auto fails = [] {
        const NoDescriptorsLeft exhausted(STDERR_FILENO);
        throw std::system_error(EMFILE, std::system_category(), "in the middle of it");
    };
    EXPECT_THROW(fails(), std::system_error);
    rlimit after{};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &after), 0);
    EXPECT_EQ(after.rlim_cur, before.rlim_cur);
    const int free_again = ::dup(STDERR_FILENO);
    EXPECT_GE(free_again, 0);
    ::close(free_again);
}
#endif

TEST(LocalStream, AClientItCannotServeIsNotTheLastOne) {
    const test::EndpointDir scratch;
    const auto path = scratch.path() / "daemon.sock";
    asio::io_context io;
    daemon::Listener listener(io, path);
    int came = 0;
    listener.start([&](transport::NativeStream) {
        if (++came == 1) {
            throw std::runtime_error("no memory for it");
        }
        listener.close();
    });
    const auto first = daemon::connect_local(path);
    ASSERT_TRUE(first);
    EXPECT_THROW(io.run(), std::runtime_error);
    const auto second = daemon::connect_local(path);
    ASSERT_TRUE(second);
    io.run();
    EXPECT_EQ(came, 2);
}

TEST(LocalStream, DestroyingAListeningEndpointDrainsPendingAccepts) {
    const test::EndpointDir scratch;
    const auto path = scratch.path() / "daemon.sock";
    asio::io_context io;
    bool accepted = false;
    {
        daemon::Listener listener(io, path);
        listener.start([&](transport::NativeStream) { accepted = true; });
    }
    io.run();
    EXPECT_FALSE(accepted);
    EXPECT_FALSE(daemon::connect_local(path));
}

TEST(LocalStream, ThePeerCanAnswerAfterTheClientClosesItsWriteHalf) {
    const test::EndpointDir scratch;
#if defined(_WIN32)
    const auto path = scratch.path() / std::string(130, 'x') / "daemon.sock";
#else
    const auto path = scratch.path() / "daemon.sock";
#endif
    ASSERT_FALSE(daemon::connect_local(path));

    asio::io_context io;
    daemon::Listener listener(io, path);
    std::optional<transport::NativeStream> peer;
    listener.start([&](transport::NativeStream stream) { peer.emplace(std::move(stream)); });
    auto client = daemon::connect_local(path);
    ASSERT_TRUE(client);
    ASSERT_EQ(io.run_one(), 1U);
    ASSERT_TRUE(peer);

    EXPECT_TRUE(daemon::write_all(client->get(), "request\n"));
    EXPECT_EQ(daemon::read_line(peer->native_handle(), 100), "request");
    daemon::close_write(client->get());
    char byte{};
    EXPECT_EQ(daemon::read_some(peer->native_handle(), {&byte, 1}), 0U);
    EXPECT_TRUE(daemon::write_all(peer->native_handle(), "reply\n"));
    EXPECT_EQ(daemon::read_line(client->get(), 100), "reply");

    listener.close();
    client.reset();
    peer.reset();
    io.run();
    EXPECT_FALSE(daemon::connect_local(path));
}

TEST(LocalStream, ASlowControlReaderDoesNotBlockTheLoopAndTheWriteExpires) {
    using namespace std::chrono_literals;
    const test::EndpointDir scratch;
    const auto path = scratch.path() / "daemon.sock";
    asio::io_context io;
    daemon::Listener listener(io, path);
    bool continued = false;
    listener.start([&](transport::NativeStream stream) {
        // Larger than either platform's kernel pipe or socket buffer.
        daemon::detail::send_control_response(std::move(stream), std::string(4U << 20U, 'x'),
                                              200ms);
        asio::post(io, [&] {
            continued = true;
            listener.close();
        });
    });
    const auto client = daemon::connect_local(path);
    ASSERT_TRUE(client);
    // This client never reads. The unrelated event runs, and then the deadline
    // closes the blocked write so that run() can finish.
    io.run();
    EXPECT_TRUE(continued);
}

#if !defined(_WIN32)
// `ulsp daemon status`, `doctor` and `report` ask what is there, as a session's shim
// does: in a shared /tmp the directory is the first comer's, and so is its answer.
TEST(LocalStream, AControlQuestionIsNotAskedThroughSomebodyElsesDirectory) {
    const test::EndpointDir theirs;
    const test::EndpointDir runtime;
    std::filesystem::create_directory_symlink(theirs.path(), runtime.path() / "ulsp");
    const char* before = std::getenv("XDG_RUNTIME_DIR");
    const std::optional<std::string> kept =
        before != nullptr ? std::optional<std::string>(before) : std::nullopt;
    ::setenv("XDG_RUNTIME_DIR", runtime.path().c_str(), 1);
    asio::io_context io;
    daemon::Listener listener(io, theirs.path() / (std::to_string(::getuid()) + ".sock"));
    EXPECT_THROW((void)daemon::ask_control("status", std::chrono::milliseconds{200}),
                 core::ConfigError);
    std::filesystem::remove(runtime.path() / "ulsp");
    EXPECT_FALSE(daemon::ask_control("status")) << "no directory, no daemon";
    if (kept) {
        ::setenv("XDG_RUNTIME_DIR", kept->c_str(), 1);
    } else {
        ::unsetenv("XDG_RUNTIME_DIR");
    }
}
#endif

#if !defined(_WIN32)
// A daemon whose answers wait reads no further. A shim that waited for it to read, and
// not for what it says, would wait for ever.
TEST(LocalStream, TheShimTakesAnswersWhileTheDaemonTakesNoQuestions) {
    const std::string questions(std::size_t{4} << 20, 'q'); // over every buffer on the way
    const std::string answers(questions.size(), 'a');
    std::array<int, 2> ends{};
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends.data()), 0);
    daemon::OwnedHandle served(ends[0]);
    daemon::OwnedHandle shims(ends[1]);
    test::ProcessPipe in;
    test::ProcessPipe out;
    const pid_t shim = ::fork();
    ASSERT_GE(shim, 0);
    if (shim == 0) {
        ::dup2(in[0], STDIN_FILENO);
        ::dup2(out[1], STDOUT_FILENO);
        ::close(in[1]); // or its input never ends
        ::close(served.get());
        ::_exit(daemon::forward_stdio(shims.get()).value_or(99));
    }
    shims = {};
    daemon::OwnedHandle asks(in.release(1));
    const daemon::OwnedHandle reads(out.release(0));
    ::close(out.release(1));
    daemon::limit_waits(served.get(), std::chrono::seconds{20}); // a failure ends, too
    const std::jthread client([&] {
        EXPECT_TRUE(daemon::write_all(asks.get(), questions));
        asks = {};
    });
    std::string got;
    std::jthread reader([&] {
        std::array<char, 65536> more{};
        while (const auto size = daemon::read_some(reads.get(), more)) {
            got.append(more.data(), size);
        }
    });
    const bool taken = daemon::write_all(served.get(), answers);
    EXPECT_TRUE(taken) << "it waits for the daemon to read";
    std::size_t asked = 0;
    std::array<char, 65536> more{};
    while (const auto size = daemon::read_some(served.get(), more)) {
        asked += size;
    }
    EXPECT_EQ(asked, questions.size());
    EXPECT_TRUE(daemon::write_all(served.get(), daemon::encode_ending(7)));
    served = {};
    int status = 0;
    ASSERT_EQ(::waitpid(shim, &status, 0), shim);
    EXPECT_EQ(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 7);
    reader.join();
    EXPECT_TRUE(got == answers) << got.size();
}
#endif

TEST(LocalStream, AClosedDuplexConnectionCanBeDestroyedFromItsCloseCallback) {
    const test::EndpointDir scratch;
    const auto path = scratch.path() / "daemon.sock";
    asio::io_context io;
    daemon::Listener listener(io, path);
    const core::SystemClock clock;
    core::Logger log({}, clock);
    std::unique_ptr<transport::StreamConnection> connection;
    listener.start([&](transport::NativeStream stream) {
        connection = std::make_unique<transport::StreamConnection>(
            io, std::move(stream), transport::Framing::newline, log);
        connection->start([](std::string_view) {}, [] {},
                          [&] {
                              listener.close();
                              connection.reset();
                          });
    });
    const auto client = daemon::connect_local(path);
    ASSERT_TRUE(client);
    ASSERT_EQ(io.run_one(), 1U); // accept the connection
    ASSERT_TRUE(connection);
    ASSERT_EQ(io.run_one(), 1U); // queue a read with no bytes to receive
    connection->close();
    io.run();
    EXPECT_FALSE(connection);
}

} // namespace
