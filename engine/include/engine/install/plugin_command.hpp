// `ulsp plugin …` on the command line (ADR 0018, docs/plugins/distribution.md):
//
//     ulsp plugin install [<git-url>[@<ref>]]   pin one, or fetch what ulsp.lock pins
//     ulsp plugin update [<name>]               resolve the pinned refs again
//     ulsp plugin remove <name>
//     ulsp plugin list
//     ulsp plugin check <dir>                   validate a plugin directory as the daemon would
//
// The verbs and the lockfile they write are a public contract.
#ifndef ULSP_ENGINE_INSTALL_PLUGIN_COMMAND_HPP
#define ULSP_ENGINE_INSTALL_PLUGIN_COMMAND_HPP

#include "engine/install/plugin_install.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::install {

struct PluginCommand {
    enum class Verb : std::uint8_t { help, install, update, remove, list, check };

    Verb verb = Verb::help;
    /// install: `<git-url>[@<ref>]` or empty; update: a name or empty; remove:
    /// a name; check: a directory.
    std::string argument;
    /// `--root <dir>`: the workspace holding ulsp.lock. Default: the current directory.
    std::optional<std::filesystem::path> root;
};

/// `args` is argv without argv[0], starting at `plugin`. Throws `ConfigError`
/// naming the word that is wrong.
PluginCommand parse_plugin_command(std::span<const std::string_view> args);

/// Runs one parsed command against `env` and returns what to print. `env.root`
/// is used as given; `command.root` is the caller's to apply.
std::string run_plugin(const PluginCommand& command, const PluginEnv& env);

/// `Fetch` over `update::http_get` — HTTPS, or plain HTTP to a loopback host.
/// The only network access of `ulsp plugin`.
Fetch http_fetch();

/// Runs `ulsp plugin …` when `args` is one; otherwise returns nothing. Exit
/// code 0, 2 for bad usage or configuration, 1 for anything else.
std::optional<int> run_plugin_command(std::span<const std::string_view> args);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_COMMAND_HPP
