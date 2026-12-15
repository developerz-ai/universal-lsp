// The plugin store: where the plugins `ulsp.lock` pins live on this machine,
// one directory per content hash (`<store>/<64 hex>/plugin.lua …`), shared by
// every project that pins the same bytes (ADR 0018). `ulsp plugin install`
// fills it (engine/install/plugin_install.hpp); this file only reads it, from
// the local filesystem — a serving process never fetches a plugin.
#ifndef ULSP_ENGINE_PLUGIN_STORE_HPP
#define ULSP_ENGINE_PLUGIN_STORE_HPP

#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/manifest.hpp"

#include <filesystem>
#include <vector>

namespace ulsp::plugin {

/// `<store>/<the hex digits of plugin.content>`. Pure: creates nothing.
std::filesystem::path store_dir(const std::filesystem::path& store, const LockedPlugin& plugin);

/// Every plugin `<workspace_root>/ulsp.lock` pins, loaded from `store` through
/// the same `load_plugin_dir` an official plugin's files go through; none when
/// there is no lockfile. A `Registry` over these plus the official plugins is
/// what refuses a clash of names, language ids or extensions.
///
/// Throws `ConfigError` for a malformed lockfile, and `PluginError` naming the
/// plugin and the command that fixes it when the store lacks a pinned plugin
/// or holds one under another name. Never reaches the network.
std::vector<Plugin> load_locked_plugins(const std::filesystem::path& workspace_root,
                                        const std::filesystem::path& store,
                                        const LoadOptions& options);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_STORE_HPP
