// The command table as `ulsp help --json` answers it.
#ifndef ULSP_ENGINE_SRC_CLI_HELP_HPP
#define ULSP_ENGINE_SRC_CLI_HELP_HPP

#include "engine/cli/command.hpp"
#include "engine/rpc/json.hpp"

#include <string_view>
#include <vector>

namespace ulsp::cli {

/// The commands `topic` is about: one, every one of a verb, or all ("").
/// Throws UsageError for an unknown topic.
std::vector<const Command*> commands_about(std::string_view topic);

/// `data.commands` and `data.exit_codes`.
void help_data(rpc::MutDoc& doc, rpc::MutVal data, std::string_view topic);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_SRC_CLI_HELP_HPP
