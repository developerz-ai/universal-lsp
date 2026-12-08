#include "engine/runner/runner.hpp"

#include "engine/core/thread_pool.hpp"
#include "engine/lsp/server.hpp"
#include "engine/mcp/server.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/runner/command_line.hpp"
#include "engine/version.h"
#include "runner/parent_watch.hpp"
#include "transport/stream_connection.hpp"

#include <asio/signal_set.hpp>

#include <cerrno>
#include <csignal>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
#include <unistd.h>
#else
#include <windows.h>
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
};

/// The front-end for `protocol`, registered on `dispatcher`; destroyed (and
/// so drained) before the dispatcher.
struct FrontEnd {
    std::optional<mcp::McpServer> mcp;
    std::optional<lsp::LspServer> lsp;

    FrontEnd(rpc::Dispatcher& dispatcher, const core::Clock& clock, const ToolsFactory& tools,
             const BackendFactory& backend) {
        switch (dispatcher.protocol()) {
        case rpc::Protocol::mcp:
            mcp.emplace(dispatcher, tools(clock));
            return;
        case rpc::Protocol::lsp:
            lsp.emplace(dispatcher, std::vector<lsp::LanguageTier>{},
                        backend ? backend(clock) : nullptr);
            return;
        }
    }
};

int serve(asio::io_context& io, rpc::Protocol protocol, NativeStream input, NativeStream output,
          core::Logger& log, const core::Clock& clock, const ToolsFactory& tools,
          const BackendFactory& backend, const Watchers* watchers) {
    core::InteractivePool pool(core::default_thread_count());
    transport::StreamConnection connection(io, std::move(input), std::move(output),
                                           framing_for(protocol), log);
    rpc::Dispatcher dispatcher(
        protocol, pool, [&connection](std::string body) { connection.send(std::move(body)); }, log);
    const FrontEnd front_end(dispatcher, clock, tools, backend);

    dispatcher.on_exit([&connection] { connection.close(); });
    if (watchers != nullptr) {
        watchers->arm([&dispatcher, &connection] {
            dispatcher.cancel_all();
            connection.close();
        });
    }
    connection.start(
        [&dispatcher](std::string_view body) { dispatcher.receive(body); },
        // EOF: answer what is still in flight, then close.
        [&dispatcher, &connection] { dispatcher.when_idle([&connection] { connection.close(); }); },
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
                const core::Clock& clock, const ToolsFactory& tools,
                const BackendFactory& backend) {
    asio::io_context io;
    return serve(io, protocol, adopt_copy(io, input_fd), adopt_copy(io, output_fd), log, clock,
                 tools, backend, nullptr);
}
#endif

int run_stdio(rpc::Protocol protocol, const ToolsFactory& tools, const BackendFactory& backend) {
    asio::io_context io;
    const core::SystemClock clock;
    core::Logger log(core::LogConfig{}, clock); // stderr: stdout is the protocol

#if defined(_WIN32)
    NativeStream input(io, ::GetStdHandle(STD_INPUT_HANDLE));
    NativeStream output(io, ::GetStdHandle(STD_OUTPUT_HANDLE));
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
            },
    };
    return serve(io, protocol, std::move(input), std::move(output), log, clock, tools, backend,
                 &watchers);
}

int run_cli(std::span<const std::string_view> args, const ToolsFactory& tools,
            const BackendFactory& backend) {
    core::Result<Command> parsed = parse_command_line(args);
    if (!parsed) {
        std::cerr << parsed.error().what() << "\n\n" << usage();
        return 2;
    }
    const Command& command = parsed.value();
    switch (command.kind) {
    case Command::Kind::version:
        std::cout << version_string() << '\n';
        return 0;
    case Command::Kind::help:
        std::cout << usage();
        return 0;
    case Command::Kind::serve:
        if (!command.no_daemon) {
            std::cerr << "ulsp: the shared daemon is not built yet (plan 101 slice 16); "
                         "run `ulsp serve --"
                      << rpc::to_string(command.protocol) << " --no-daemon`\n";
            return 2;
        }
        try {
            return run_stdio(command.protocol, tools, backend);
        } catch (const core::Error& e) {
            std::cerr << "ulsp: " << e.what() << '\n';
            return 1;
        }
    }
    return 2;
}

} // namespace ulsp::runner
