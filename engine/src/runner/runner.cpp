#include "engine/runner/runner.hpp"

#include "engine/core/interactive_pool.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "runner/parent_watch.hpp"
#include "transport/stream_connection.hpp"

#include <asio/signal_set.hpp>

#include <cerrno>
#include <csignal>
#include <functional>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
#include <unistd.h>
#else
#include "runner/windows_stdio.hpp"
#endif

namespace ulsp::runner {
namespace {

using transport::NativeStream;

transport::Framing framing_for(rpc::Protocol protocol) noexcept {
    switch (protocol) {
    case rpc::Protocol::lsp:
        return transport::Framing::content_length;
    case rpc::Protocol::mcp:
        return transport::Framing::newline;
    }
    return transport::Framing::content_length;
}

/// Stops a session from outside the protocol: signals, parent death.
struct Watchers {
    std::function<void(const std::function<void()>& stop)> arm;
    std::function<void()> disarm;
    std::function<void()> begin_drain = {};
};

int serve(asio::io_context& io, rpc::Protocol protocol, NativeStream input, NativeStream output,
          core::Logger& log, const FrontEndFactory& make_front_end, const Watchers* watchers) {
    core::InteractivePool pool(core::default_thread_count());
    transport::StreamConnection connection(io, std::move(input), std::move(output),
                                           framing_for(protocol), log);
    rpc::Dispatcher dispatcher(
        protocol, pool, [&connection](std::string body) { connection.send(std::move(body)); }, log);
    const std::unique_ptr<FrontEnd> front_end = make_front_end(dispatcher);

    const auto close = [&connection, watchers] {
        if (watchers != nullptr && watchers->begin_drain) {
            watchers->begin_drain();
        }
        connection.close();
    };
    dispatcher.on_exit(close);
    connection.hold_while([&dispatcher] { return dispatcher.full(); });
    dispatcher.on_room([&connection] { connection.resume(); });
    if (watchers != nullptr) {
        watchers->arm([&dispatcher, close] {
            dispatcher.cancel_all();
            close();
        });
    }
    connection.start([&dispatcher](std::string_view body) { dispatcher.receive(body); },
                     // EOF: answer what is still in flight, then close.
                     [&dispatcher, close] { dispatcher.when_idle(close); },
                     [watchers] {
                         if (watchers != nullptr) {
                             watchers->disarm();
                         }
                     });
    io.run();
    return connection.protocol_failed() ? 1 : dispatcher.lifecycle().exit_code();
}

} // namespace

#if !defined(_WIN32)
namespace {

/// A descriptor of our own for `fd`: Asio closes what it is given.
NativeStream adopt_copy(asio::io_context& io, int fd) {
    const int copy = ::dup(fd);
    if (copy < 0) {
        throw core::IoError("runner",
                            "dup(" + std::to_string(fd) +
                                ") failed: " + std::system_category().message(errno),
                            "pass an open descriptor; raise the descriptor limit if it is hit");
    }
    return {io, copy};
}

} // namespace

int run_session(rpc::Protocol protocol, int input_fd, int output_fd, core::Logger& log,
                const FrontEndFactory& front_end) {
    asio::io_context io;
    return serve(io, protocol, adopt_copy(io, input_fd), adopt_copy(io, output_fd), log, front_end,
                 nullptr);
}
#endif

int run_stdio(rpc::Protocol protocol, const FrontEndFactory& front_end) {
    asio::io_context io;
    const core::SystemClock clock;
    core::Logger log(core::LogConfig{}, clock); // stderr: stdout is the protocol

#if defined(_WIN32)
    WindowsStdio stdio(io);
#else
    // A vanished reader must be a write error, not a process-killing signal.
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        throw core::IoError("runner::run_stdio", "cannot ignore SIGPIPE",
                            "report the platform; runner mode needs POSIX signals");
    }
    NativeStream input = adopt_copy(io, STDIN_FILENO);
    NativeStream output = adopt_copy(io, STDOUT_FILENO);
#endif

    asio::signal_set signals(io, SIGTERM, SIGINT);
#if !defined(_WIN32)
    signals.add(SIGHUP);
#endif
    std::optional<ParentWatch> parent;
    const Watchers watchers{
        .arm =
            [&](const std::function<void()>& stop) {
                signals.async_wait([stop](const std::error_code& error, int /*signal*/) {
                    if (!error) {
                        stop();
                    }
                });
                parent.emplace(io, stop);
            },
        .disarm =
            [&] {
                std::error_code ignored;
                signals.cancel(ignored);
                if (parent) {
                    parent->cancel();
                }
#if defined(_WIN32)
                stdio.end_drain();
#endif
            },
#if defined(_WIN32)
        .begin_drain = [&] { stdio.begin_drain(); },
#endif
    };
#if defined(_WIN32)
    return serve(io, protocol, std::move(stdio.input), std::move(stdio.output), log, front_end,
                 &watchers);
#else
    return serve(io, protocol, std::move(input), std::move(output), log, front_end, &watchers);
#endif
}

} // namespace ulsp::runner
