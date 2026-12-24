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

#include "engine/cli/answer.hpp"
#include "engine/install/plugin_install.hpp"

namespace ulsp::install {

/// Runs one parsed `plugin` command against `env` (`env.root` as given; the caller
/// applies --root).
cli::Answer run_plugin(const cli::Parsed& parsed, const PluginEnv& env, cli::Output& out);

/// `Fetch` over `update::http_get` — HTTPS, or plain HTTP to a loopback host.
/// The only network access of `ulsp plugin`.
Fetch http_fetch();

/// Runs `ulsp plugin …` over this user's plugin store and the project of --root.
cli::Answer run_plugin_command(const cli::Parsed& parsed, cli::Output& out);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_COMMAND_HPP
