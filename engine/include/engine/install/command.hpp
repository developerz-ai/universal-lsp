// `ulsp install --client <x>` and `ulsp uninstall --client <x>` on the command
// line: register ulsp's MCP server with an agent or editor, and take it out
// again byte for byte.
#ifndef ULSP_ENGINE_INSTALL_COMMAND_HPP
#define ULSP_ENGINE_INSTALL_COMMAND_HPP

#include "engine/core/error.hpp"
#include "engine/install/clients.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::install {

struct InstallCommand {
    bool uninstall = false;
    std::string client;
    bool dry_run = false;
    /// Claude Code: also the PreToolUse hook (install); uninstall always removes it.
    bool hooks = false;
    bool help = false;
};

/// `args` is argv without argv[0], starting at `install` / `uninstall`.
core::Result<InstallCommand> parse_install_command(std::span<const std::string_view> args);

/// How a client should start this binary: `npx -y @developerz.ai/ulsp …` when
/// npm manages it (its path changes on every npm update), else its absolute path.
LaunchCommand launch_command(const std::filesystem::path& executable);

/// What `ulsp update` says last: one line naming the clients whose ulsp entry is
/// outdated, or "". `replaced`: the binary just changed, and which entries the new
/// version writes differently only it can tell, so every installed client is named.
/// Changes nothing.
std::string entries_after_update(bool replaced);

/// Before `ulsp update --rollback`: `settle_installs` over this user's install
/// records, so the older binary reads them as it wrote them.
core::Result<std::string> settle_before_rollback();

/// Runs `ulsp install …` / `ulsp uninstall …` / `ulsp plugin …`
/// (plugin_command.hpp) when `args` is one; otherwise returns nothing.
std::optional<int> run_install_command(std::span<const std::string_view> args);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_COMMAND_HPP
