// The `ulsp` command line. Parsing lives here, not in cli/, so it is tested
// like any other boundary; cli/main.cpp only forwards argv.
#ifndef ULSP_ENGINE_RUNNER_COMMAND_LINE_HPP
#define ULSP_ENGINE_RUNNER_COMMAND_LINE_HPP

#include "engine/core/error.hpp"
#include "engine/rpc/session.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace ulsp::runner {

struct Command {
    enum class Kind : std::uint8_t { version, help, serve };

    Kind kind = Kind::help;
    rpc::Protocol protocol = rpc::Protocol::lsp;
    /// `--no-daemon`: runner mode (ADR 0013), in-process, ends with stdin.
    bool no_daemon = false;
};

/// `args` excludes argv[0]. Bad usage is a `ConfigError` naming the argument.
core::Result<Command> parse_command_line(std::span<const std::string_view> args);

std::string_view usage() noexcept;

} // namespace ulsp::runner

#endif // ULSP_ENGINE_RUNNER_COMMAND_LINE_HPP
