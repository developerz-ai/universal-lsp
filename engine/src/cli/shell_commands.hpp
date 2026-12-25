// What a shell can run of the calls an answer offers next: it has the verbs, not the tools.
#ifndef ULSP_ENGINE_SRC_CLI_SHELL_COMMANDS_HPP
#define ULSP_ENGINE_SRC_CLI_SHELL_COMMANDS_HPP

#include "engine/render/text_frame.hpp"

#include <optional>
#include <string>

namespace ulsp::cli {

/// The command line that asks what `call` asks, of the workspace `root` when the command
/// answered was given one. InvariantError for a tool no verb stands for.
std::string shell_command(const render::Call& call, const std::optional<std::string>& root);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_SRC_CLI_SHELL_COMMANDS_HPP
