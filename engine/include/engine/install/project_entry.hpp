// The ulsp entry of a repository that several people share: `mcpServers.ulsp` in the
// `.mcp.json` of its root, which is committed. Whoever opens the repository has it before
// they have heard of ulsp, so it starts the ulsp that is installed and fetches one where
// there is none.
//
// No install record, unlike a person's own configuration (installer.hpp): the file came with
// the checkout, and git has its history. What the entry says is the evidence. One that starts
// ulsp in a way `ulsp install`, the docs or an earlier version wrote is replaced or removed;
// any other is somebody's choice and is left alone.
#ifndef ULSP_ENGINE_INSTALL_PROJECT_ENTRY_HPP
#define ULSP_ENGINE_INSTALL_PROJECT_ENTRY_HPP

#include "engine/cli/cli.hpp"
#include "engine/core/error.hpp"
#include "engine/install/json_edit.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::install {

/// What the entry has `sh -c` run. An installed ulsp starts at once and without a network;
/// else bunx fetches the published one, or npx where there is no Bun. npx is last: in a
/// project whose package.json asks for Bun it refuses to run. The names are run, not the paths
/// `command -v` prints, for a path may hold a space.
///
/// The one place this text is written: scripts/shared-entry.test.ts holds every copy to it.
inline constexpr std::string_view kSharedLaunch =
    "command -v ulsp >/dev/null && exec ulsp serve --mcp; "
    "exec $(command -v bunx >/dev/null && echo bunx || echo npx -y) "
    "@developerz.ai/ulsp@latest serve --mcp";

/// The entry's value: `type`, `command`, `args`.
FlatObject shared_entry();

/// What the entry `value` (JSON) starts; never `no_file`, `absent` or `unreadable`.
cli::ProjectEntry::State what_starts(std::string_view value);

/// The command line the entry `value` (JSON) starts, quoted for a shell; "" when it has none.
std::string command_line_of(std::string_view value);

/// The entry in `root`'s `.mcp.json`, for `ulsp doctor`. Reads only.
cli::ProjectEntry project_entry(const std::filesystem::path& root);

/// Writes the entry into `root`'s `.mcp.json`, or, with `dry_run`, returns the diff. An older
/// one is replaced where it stands, with what else its object holds (`env`) kept. A file that
/// was there before is retained under `recoveries`. Returns the report.
core::Result<std::string> install_project(const std::filesystem::path& root,
                                          const std::filesystem::path& recoveries, bool dry_run);

/// Takes it out again, and the file with it when nothing else is in there.
core::Result<std::string> uninstall_project(const std::filesystem::path& root,
                                            const std::filesystem::path& recoveries, bool dry_run);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PROJECT_ENTRY_HPP
