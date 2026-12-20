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
#include <memory>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {
class LanguageRegistry;
} // namespace ulsp::analysis::parse

namespace ulsp::plugin {

class Registry;

/// `<store>/<the hex digits of plugin.content>`. Pure: creates nothing. Throws
/// `InvariantError` for a pin without a content hash (a version 1 pin).
std::filesystem::path store_dir(const std::filesystem::path& store, const LockedPlugin& plugin);

/// The plugin `pin` names, loaded from `store` through the same `load_plugin`
/// an official plugin's files go through. `lockfile` names ulsp.lock in errors.
///
/// Throws `PluginError` naming the plugin and the command that fixes it when
/// the pin is a version 1 pin, the store lacks it, or it holds a plugin of
/// another name; `IntegrityError` when the stored files do not hash to
/// `pin.content`. Never reaches the network.
Plugin load_stored_plugin(const std::filesystem::path& store, const LockedPlugin& pin,
                          const LoadOptions& options, std::string_view lockfile);

/// `load_stored_plugin` for every plugin `<workspace_root>/ulsp.lock` pins;
/// none when there is no lockfile. A `Registry` over these plus the official
/// plugins is what refuses a clash of names, language ids or extensions.
/// Also throws `ConfigError` for a malformed lockfile.
std::vector<Plugin> load_locked_plugins(const std::filesystem::path& workspace_root,
                                        const std::filesystem::path& store,
                                        const LoadOptions& options);

/// A shared plugin registry holding the loaded plugins of one workspace.
/// Shared so neither a reload nor a drop frees the Lua states a callback may
/// still be using. Also installs the analysis callback bridge.
///
/// Throws PluginError for a clash of names, ids or extensions, never dropping
/// one silently. No network: the plugins are already loaded.
std::shared_ptr<const Registry> registry_for_plugins(std::vector<Plugin> plugins,
                                                     const LoadOptions& options);

/// `load_locked_plugins` then `registry_for_plugins`, for one workspace.
std::shared_ptr<const Registry>
load_locked_plugin_registry(const std::filesystem::path& workspace_root,
                            const std::filesystem::path& store, const LoadOptions& options);

/// The shared language registry for one workspace: official languages plus
/// every language its locked plugins declare. Declared here for callers that
/// only hold a `shared_ptr`; defined in `ulsp_index`, where analysis is linked.
/// Equivalently `build_language_registry(load_locked_plugin_registry(...))`.
std::shared_ptr<const analysis::parse::LanguageRegistry>
load_locked_registry(const std::filesystem::path& workspace_root,
                     const std::filesystem::path& store, const LoadOptions& options);

std::shared_ptr<const analysis::parse::LanguageRegistry>
build_language_registry(const std::shared_ptr<const Registry>& plugins);

/// The path to watch for the reload, and its content fingerprint. The
/// fingerprint is content, not mtime: a rename or a touch changes no bytes.
std::filesystem::path lockfile_path(const std::filesystem::path& workspace_root);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_STORE_HPP
