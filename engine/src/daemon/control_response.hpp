#ifndef ULSP_ENGINE_DAEMON_CONTROL_RESPONSE_HPP
#define ULSP_ENGINE_DAEMON_CONTROL_RESPONSE_HPP

#include "engine/core/units.hpp"
#include "engine/rpc/json.hpp"
#include "transport/stream_connection.hpp"

#include <asio/steady_timer.hpp>
#include <asio/write.hpp>

#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace ulsp::daemon::detail {

/// How the answer to a control command begins when the daemon could not make it; to a
/// `--json` one, an object with nothing but `error`.
inline constexpr std::string_view control_error = "error: ";

/// What `make` answers to `command`, or why it could not: a client that asks is told, not
/// left with a closed socket.
template <class F>
std::string control_text(std::string_view command, F&& make) {
    try {
        return std::forward<F>(make)();
    } catch (const std::exception& e) {
        if (!command.ends_with(" --json")) {
            return std::string(control_error) + e.what() + "\n";
        }
        rpc::MutDoc doc;
        const auto answer = doc.object();
        doc.set(answer, "error", doc.string(e.what()));
        return doc.write(answer);
    }
}

/// `ulsp daemon stats`: a number or a yes/no each, in this order.
using Stats = std::vector<std::pair<std::string, std::variant<std::int64_t, bool>>>;

/// The line of `n` for a person: a size and a time with their unit, which `--json` leaves out.
inline std::string stat_line(const std::string& key, std::int64_t n) {
    if (key == "anon_rss" || key == "mapped_rss" || key == "memory_budget") {
        return key + ": " + core::size_text(static_cast<std::uint64_t>(n)) + "\n";
    }
    if (key == "idle_exit_ms") {
        return "idle_exit: " +
               (n == 0 ? "never" : core::duration_text(std::chrono::milliseconds(n))) + "\n";
    }
    if (key == "context_switches") {
        return key + ": " + core::count_text(static_cast<std::uint64_t>(n)) + "\n";
    }
    return key + ": " + std::to_string(n) + "\n";
}

inline std::string stats_text(const Stats& stats) {
    std::string out;
    for (const auto& [key, value] : stats) {
        const auto* flag = std::get_if<bool>(&value);
        out += flag != nullptr ? key + ": " + (*flag ? "true" : "false") + "\n"
                               : stat_line(key, std::get<std::int64_t>(value));
    }
    return out;
}

inline std::string stats_json(const Stats& stats) {
    rpc::MutDoc doc;
    const auto data = doc.object();
    for (const auto& [key, value] : stats) {
        const auto* flag = std::get_if<bool>(&value);
        doc.set(data, key,
                flag != nullptr ? doc.boolean(*flag) : doc.integer(std::get<std::int64_t>(value)));
    }
    return doc.write(data);
}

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
