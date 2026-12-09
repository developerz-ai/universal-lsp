#include "daemon/control_response.hpp"
#include "daemon/socket.hpp"
#include "endpoint_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"

#include <asio/post.hpp>
#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {

using namespace ulsp;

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
