// `ulsp plugin install | update | remove | list`: community plugins from git
// forges, pinned in `<root>/ulsp.lock` to a commit and a content hash, kept in
// the plugin store (ADR 0018, docs/plugins/distribution.md).
//
// Only these commands fetch. Each plugin is validated exactly as the daemon
// will load it — schema, rules, callbacks, and a clash check against the
// official plugins and the project's other pins — in a staging directory,
// before the store or the lockfile changes: a refused plugin leaves no trace.
//
// Every function throws a `core::Error` naming the plugin and the fix:
// `ConfigError` (usage, lockfile), `IoError` (fetch, disk), `IntegrityError`
// (the bytes are not what was pinned), `PluginError` (the plugin is invalid).
#ifndef ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP
#define ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP

#include "engine/core/error.hpp"
#include "engine/install/plugin_source.hpp"
#include "engine/plugin/manifest.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ulsp::install {

/// The body of a 200 response to GET `url`, redirects followed. The command
/// line passes `http_fetch()` (plugin_command.hpp); tests pass a table.
using Fetch = std::function<core::Result<std::string>(const std::string& url)>;

struct PluginEnv {
    std::filesystem::path root;  // the workspace: holds ulsp.lock
    std::filesystem::path store; // plugin/store.hpp
    Fetch fetch;
    plugin::LoadOptions options;
};

/// Fetches `source`, validates it, stores it and pins it under its manifest's
/// name; a plugin already pinned from the same URL is re-pinned to this ref.
/// Returns the line to print.
std::string install_plugin(const PluginEnv& env, const PluginSource& source);

/// Makes the store hold every plugin ulsp.lock pins: fetches the missing ones
/// by commit and refuses any whose content hash is not the pinned one. Fetches
/// nothing when the store is complete. Never writes ulsp.lock.
std::string restore_plugins(const PluginEnv& env);

/// Resolves each pin's `ref` again (`name` empty: every pin) and moves the pin
/// when it names a new commit. A pin whose ref is a commit id never moves.
std::string update_plugins(const PluginEnv& env, std::string_view name);

/// Takes `name` out of ulsp.lock. The store is shared between projects and is
/// left alone.
std::string remove_plugin(const PluginEnv& env, std::string_view name);

/// One line per pin: name, ref, commit, and whether the store holds it
/// (`installed`), lacks it (`missing`) or holds other bytes (`modified`).
std::string list_plugins(const PluginEnv& env);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP
