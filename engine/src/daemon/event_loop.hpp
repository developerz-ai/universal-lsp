// The daemon's I/O loop. The bytes of every session pass through handlers on one thread,
// and asio gives what a handler throws to whoever called run(): unguarded, one request
// that fails ends the process, and every other session with it.
#ifndef ULSP_ENGINE_DAEMON_EVENT_LOOP_HPP
#define ULSP_ENGINE_DAEMON_EVENT_LOOP_HPP

#include "engine/core/log.hpp"

#include <asio/io_context.hpp>

#include <exception>
#include <string>

namespace ulsp::daemon::detail {

/// Runs `io` until nothing is left to wait for. A handler that throws is logged and ends
/// nothing but itself: one that others depend on arms the next wait before it does
/// anything that may fail.
inline void run_handlers(asio::io_context& io, core::Logger& log) {
    for (;;) {
        try {
            io.run();
            return;
        } catch (const std::exception& e) {
            log.log(core::LogLevel::error,
                    std::string("a request failed, the daemon goes on: ") + e.what());
        }
    }
}

} // namespace ulsp::daemon::detail

#endif // ULSP_ENGINE_DAEMON_EVENT_LOOP_HPP
