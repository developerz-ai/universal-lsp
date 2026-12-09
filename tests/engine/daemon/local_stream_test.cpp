#include "daemon/socket.hpp"
#include "endpoint_dir.hpp"

#include <gtest/gtest.h>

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

TEST(LocalStream, TheInstanceLockIsExclusiveAndReacquirableAfterClose) {
    const test::TempDir scratch;
    const auto path = scratch.path() / "instance.lock";
    auto lock = daemon::FileLock::try_lock(path);
    ASSERT_TRUE(lock);
    EXPECT_FALSE(daemon::FileLock::try_lock(path));
    lock.reset();
    EXPECT_TRUE(daemon::FileLock::try_lock(path));
}

} // namespace
