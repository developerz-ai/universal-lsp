#include "engine/plugin/store.hpp"

#include "engine/core/error.hpp"

#include <optional>
#include <string>
#include <system_error>

namespace ulsp::plugin {

std::filesystem::path store_dir(const std::filesystem::path& store, const LockedPlugin& plugin) {
    return store / plugin.content.substr(plugin.content.find(':') + 1);
}

std::vector<Plugin> load_locked_plugins(const std::filesystem::path& workspace_root,
                                        const std::filesystem::path& store,
                                        const LoadOptions& options) {
    std::vector<Plugin> out;
    const std::optional<Lockfile> lock = load_lockfile(workspace_root);
    if (!lock.has_value()) {
        return out;
    }
    const std::string lockfile = (workspace_root / "ulsp.lock").generic_string();
    for (const LockedPlugin& pinned : lock->plugins) {
        const std::filesystem::path dir = store_dir(store, pinned);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(dir / "plugin.lua", ec)) {
            throw core::PluginError(
                lockfile,
                "plugin '" + pinned.name + "' (" + pinned.content +
                    ") is pinned but not in the plugin store " + store.generic_string(),
                "run `ulsp plugin install` in " + workspace_root.generic_string() +
                    " once, with network access; serving never fetches");
        }
        Plugin plugin = load_plugin_dir(dir, options);
        if (plugin.manifest.name != pinned.name) {
            throw core::PluginError(lockfile,
                                    "[plugin." + pinned.name + "] holds a plugin named '" +
                                        plugin.manifest.name + "'",
                                    "run `ulsp plugin remove " + pinned.name +
                                        "` and install it again; do not edit ulsp.lock by hand");
        }
        out.push_back(std::move(plugin));
    }
    return out;
}

} // namespace ulsp::plugin
