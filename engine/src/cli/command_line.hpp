// The command lines an answer prints for its reader to run as they are.
#ifndef ULSP_ENGINE_SRC_CLI_COMMAND_LINE_HPP
#define ULSP_ENGINE_SRC_CLI_COMMAND_LINE_HPP

#include "engine/cli/command.hpp"
#include "engine/render/text_frame.hpp"

#include <map>
#include <string>
#include <vector>

namespace ulsp::cli {

using Flags = std::map<std::string, std::vector<std::string>, std::less<>>;

/// `ulsp <command> [--flag[=value]...] [operand...]`, quoted for a shell.
std::string command_line(const Command& command, const Flags& flags,
                         const std::vector<std::string>& operands);

/// `asked` again with `operand` for its operand `at`.
std::string asked_again(const Parsed& asked, std::size_t at, const std::string& operand);

/// The command that asks what `call` asks an MCP tool, of the repository `asked` was about.
/// "" when none does (render::CallWriter).
std::string as_command(const render::Call& call, const Parsed& asked);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_SRC_CLI_COMMAND_LINE_HPP
