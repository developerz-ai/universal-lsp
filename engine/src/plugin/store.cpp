#include "engine/plugin/store.hpp"

#include "engine/core/error.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/tree.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <system_error>

namespace ulsp::plugin {

std::filesystem::path store_dir(const std::filesystem::path& store, const LockedPlugin& plugin) {
    const std::size_t colon = plugin.content.find(':');
    if (colon == std::string::npos || colon + 1 == plugin.content.size()) {
        throw core::InvariantError("plugin::store_dir",
                                   "plugin '" + plugin.name + "' has no content hash",
                                   "migrate a version 1 pin (`ulsp plugin install`) before "
                                   "asking where it is stored");
    }
    return store / plugin.content.substr(colon + 1);
}

Plugin load_stored_plugin(const std::filesystem::path& store, const LockedPlugin& pin,
                          const LoadOptions& options, std::string_view lockfile) {
    const std::string fetch_fix = "run `ulsp plugin install` in the project root once, with "
                                  "network access; serving never fetches";
    if (pin.content.empty()) {
        throw core::PluginError(std::string(lockfile),
                                "plugin '" + pin.name +
                                    "' is a version 1 pin, with no content hash to check it by",
                                fetch_fix + " (it rewrites ulsp.lock as version 2)");
    }
    const std::filesystem::path dir = store_dir(store, pin);
    std::error_code ec;
    if (!std::filesystem::exists(std::filesystem::symlink_status(dir, ec))) {
        throw core::PluginError(std::string(lockfile),
                                "plugin '" + pin.name + "' (" + pin.content +
                                    ") is pinned but not in the plugin store " +
                                    store.generic_string(),
                                fetch_fix);
    }
    const std::vector<TreeFile> files = read_tree(dir);
    if (const std::string actual = content_hash(files); actual != pin.content) {
        throw core::IntegrityError(std::string(lockfile),
                                   "plugin '" + pin.name + "': the plugin store's " +
                                       dir.generic_string() + " holds " + actual + ", not the " +
                                       pin.content + " that is pinned",
                                   "it was edited after install; delete that directory and run "
                                   "`ulsp plugin install`");
    }
    // Loaded from the bytes just hashed, not from a second read of the disk.
    const FileReader reader = [&files](std::string_view relative) -> std::optional<std::string> {
        const auto it = std::find_if(files.begin(), files.end(),
                                     [&](const TreeFile& f) { return f.path == relative; });
        return it == files.end() ? std::nullopt : std::optional<std::string>(it->bytes);
    };
    Plugin plugin = load_plugin(dir.generic_string(), reader, options);
    if (plugin.manifest.name != pin.name) {
        throw core::PluginError(std::string(lockfile),
                                "[plugin." + pin.name + "] holds a plugin named '" +
                                    plugin.manifest.name + "'",
                                "run `ulsp plugin remove " + pin.name +
                                    "` and install it again; do not edit ulsp.lock by hand");
    }
    return plugin;
}

std::filesystem::path lockfile_path(const std::filesystem::path& workspace_root) {
    return workspace_root / "ulsp.lock";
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
    for (const LockedPlugin& pin : lock->plugins) {
        out.push_back(load_stored_plugin(store, pin, options, lockfile));
    }
    return out;
}

std::shared_ptr<const Registry> registry_for_plugins(std::vector<Plugin> plugins,
                                                     const LoadOptions& options) {
    // Registry applies the same uniqueness rule as the language registry: two
    // plugins claiming one name, id or extension is a fail-fast config error,
    // never a silent last-wins choice. Shared so a reload cannot free the Lua
    // states an open document's callback may still use.
    auto claims = std::make_shared<const Registry>(std::move(plugins), options.budget);
    publish_callback_registry(claims);
    install_callback_bridge();
    return claims;
}

std::shared_ptr<const Registry>
load_locked_plugin_registry(const std::filesystem::path& workspace_root,
                            const std::filesystem::path& store, const LoadOptions& options) {
    return registry_for_plugins(load_locked_plugins(workspace_root, store, options), options);
}

} // namespace ulsp::plugin
