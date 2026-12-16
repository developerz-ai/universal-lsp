#include "daemon/control_response.hpp"
#include "daemon/socket.hpp"
#include "endpoint_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"

#if defined(_WIN32)
#include "transport/windows_stream_io.hpp"
#endif

#include <asio/post.hpp>
#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <chrono>
#include <memory>
#include <optional>
#include <string>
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

    rlimit before{};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &before), 0);
    const int lowest_free = ::dup(client->get());
    ASSERT_GE(lowest_free, 0);
    ::close(lowest_free);
    const rlimit exhausted{static_cast<rlim_t>(lowest_free), before.rlim_max};
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &exhausted), 0);
    listener.start([&](transport::NativeStream) { accepted = true; }); // accepts at once
    io.run_one_for(std::chrono::seconds{10});
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &before), 0);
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

TEST(LocalStream, TheInstanceLockIsExclusiveAndReacquirableAfterClose) {
    const test::TempDir scratch;
    const auto path = scratch.path() / "instance.lock";
    auto lock = daemon::FileLock::try_lock(path);
    ASSERT_TRUE(lock);
    EXPECT_FALSE(daemon::FileLock::try_lock(path));
    lock.reset();
    EXPECT_TRUE(daemon::FileLock::try_lock(path));
}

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
