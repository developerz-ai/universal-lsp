// Where each MCP client keeps its configuration, and the edits that register
// ulsp with it. Pure: the home and config directories and the launch command
// are inputs, so every client's plan is a unit test on any OS.
#ifndef ULSP_ENGINE_INSTALL_CLIENTS_HPP
#define ULSP_ENGINE_INSTALL_CLIENTS_HPP

#include "engine/core/error.hpp"
#include "engine/install/json_edit.hpp"
#include "engine/install/text_block.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ulsp::install {

// `linux_like` because `linux` is a predefined macro under GNU dialects.
enum class Platform : std::uint8_t { linux_like, macos, windows };

struct Environment {
    Platform platform = Platform::linux_like;
    std::filesystem::path home;
    /// `$XDG_CONFIG_HOME`, else `home/.config` (Linux and macOS clients that follow XDG).
    std::filesystem::path config;
    /// `%APPDATA%` on Windows; unused elsewhere.
    std::filesystem::path appdata;
    /// `$CODEX_HOME`, else `home/.codex`.
    std::filesystem::path codex_home;
};

/// How a client starts ulsp: an absolute binary path, or `npx` for npm installs.
struct LaunchCommand {
    std::string command;
    std::vector<std::string> args;
};

/// Add `name: value` to the JSON object at `path`. A RawJson value is removed
/// on uninstall only while it is still byte for byte what install wrote: it
/// is a list the user may have added their own entries to.
struct JsonEdit {
    std::vector<std::string> path;
    std::string name;
    std::variant<FlatObject, RawJson> value;
};

/// Append a marked block.
struct BlockEdit {
    BlockMarkers markers;
    std::string body;
    /// In a TOML file: the table `body` defines. Install refuses when the file has it
    /// already, in any spelling, or has a value in its way.
    std::vector<std::string> table;
    /// The same as one key of the table above it, to add by hand where that one is a
    /// value (`mcp_servers = { … }`): no `[table]` can add to it.
    std::string inline_entry;
};

struct FileEdit {
    std::filesystem::path file;
    std::variant<JsonEdit, BlockEdit> edit;
};

struct ClientPlan {
    std::string client;
    std::vector<FileEdit> edits;
    /// What the user still has to do (restart the client, ...).
    std::string next_steps;
    /// Written too when the install record, read under the install lock, already
    /// holds its file: the hook a plain `install` keeps up to date.
    std::optional<FileEdit> if_recorded;
};

/// `claude`, `codex`, `cursor`, `opencode`, `zed`, `vscode`.
std::vector<std::string_view> client_names();

/// The plan for `client`; an unknown name is a `ConfigError` listing the known ones.
/// `hooks` (Claude Code only, else a `ConfigError`): also the fail-open
/// PreToolUse hook on Grep/Glob in `~/.claude/settings.json`
/// (packaging/agents/claude-code/hooks.json).
core::Result<ClientPlan> plan_client(std::string_view client, const Environment& env,
                                     const LaunchCommand& launch, bool hooks = false);

/// The shell command Claude Code runs for the hook: the launch command's
/// program and leading arguments (npx's), then `hook pre-tool-use`.
std::string hook_command(const LaunchCommand& launch);

/// The short "when to use ulsp" text written to instruction files.
std::string_view instructions();

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_CLIENTS_HPP
