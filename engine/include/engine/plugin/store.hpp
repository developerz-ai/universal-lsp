// The plugin store: where the plugins `ulsp.lock` pins live on this machine,
// one directory per content hash (`<store>/<64 hex>/plugin.lua …`), shared by
// every project that pins the same bytes (ADR 0018). `ulsp plugin install`
// fills it (engine/install/plugin_install.hpp); this file only reads it, from
// the local filesystem — a serving process never fetches a plugin.
//
// A stored tree is hashed against its pin before it is loaded, and the plugin
// is built from the very bytes that were hashed: an edited store never runs.
#ifndef ULSP_ENGINE_PLUGIN_STORE_HPP
#define ULSP_ENGINE_PLUGIN_STORE_HPP

#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/manifest.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::plugin {

/// `<store>/<the hex digits of plugin.content>`. Pure: creates nothing. Throws
/// `InvariantError` for a pin without a content hash (a version 1 pin).
std::filesystem::path store_dir(const std::filesystem::path& store, const LockedPlugin& plugin);

/// `problem` with the pin it is about in front: some who show an error show its problem
/// alone (`ulsp doctor`, the MCP server).
std::string of_pin(const LockedPlugin& pin, std::string_view problem);

/// The plugin `pin` names, loaded from `store` through the same `load_plugin`
/// an official plugin's files go through. `lockfile` names ulsp.lock in errors.
///
/// Throws `PluginError` naming the plugin and the command that fixes it when
/// the pin is a version 1 pin, the store lacks it, or it holds a plugin of
/// another name (`EngineRefused` when it is for another version of ulsp);
/// `IntegrityError` when the stored files do not hash to `pin.content`. Never
/// reaches the network.
Plugin load_stored_plugin(const std::filesystem::path& store, const LockedPlugin& pin,
                          const LoadOptions& options, std::string_view lockfile);

/// `load_stored_plugin` for every plugin `<workspace_root>/ulsp.lock` pins;
/// none when there is no lockfile. A `Registry` over these plus the official
/// plugins is what refuses a clash of names, language ids or extensions.
/// Also throws `ConfigError` for a malformed lockfile.
std::vector<Plugin> load_locked_plugins(const std::filesystem::path& workspace_root,
                                        const std::filesystem::path& store,
                                        const LoadOptions& options);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_STORE_HPP
