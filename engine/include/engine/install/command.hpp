// `ulsp install --client <x>` and `ulsp uninstall --client <x>` on the command
// line: register ulsp's MCP server with an agent or editor, and take it out
// again byte for byte. With `--project`: with a repository (project_entry.hpp).
#ifndef ULSP_ENGINE_INSTALL_COMMAND_HPP
#define ULSP_ENGINE_INSTALL_COMMAND_HPP

#include "engine/cli/cli.hpp"
#include "engine/core/error.hpp"
#include "engine/install/clients.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace ulsp::install {

/// How a client should start this binary: `npx -y @developerz.ai/ulsp@latest …` when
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

/// Runs `ulsp install …` or `ulsp uninstall …`.
cli::Answer run_install(const cli::Parsed& parsed, cli::Output& out);

/// How every client this version knows is set up now, for `ulsp doctor`. Reads only.
std::vector<cli::ClientSetup> client_setups();
/// The same for the user of `env`, `records` being their install records.
std::vector<cli::ClientSetup> client_setups(const Environment& env, const LaunchCommand& launch,
                                            const std::filesystem::path& records);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_COMMAND_HPP
