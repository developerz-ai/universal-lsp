#ifndef ULSP_ENGINE_DAEMON_CONTROL_RESPONSE_HPP
#define ULSP_ENGINE_DAEMON_CONTROL_RESPONSE_HPP

#include "transport/stream_connection.hpp"

#include <asio/steady_timer.hpp>
#include <asio/write.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <utility>

namespace ulsp::daemon::detail {

inline void send_control_response(transport::NativeStream stream, std::string bytes,
                                  std::chrono::steady_clock::duration timeout) {
    struct Response {
        transport::NativeStream stream;
        asio::steady_timer deadline;
        std::string bytes;
    };

    const auto executor = stream.get_executor();
    auto response = std::make_shared<Response>(std::move(stream), asio::steady_timer(executor),
                                               std::move(bytes));
    response->deadline.expires_after(timeout);
    response->deadline.async_wait([response](const std::error_code& error) {
        if (!error) {
            std::error_code ignored;
            response->stream.close(ignored);
        }
    });
    asio::async_write(
        response->stream, asio::buffer(response->bytes),
        [response](const std::error_code&, std::size_t) { response->deadline.cancel(); });
}

} // namespace ulsp::daemon::detail
#endif // ULSP_ENGINE_DAEMON_CONTROL_RESPONSE_HPP
