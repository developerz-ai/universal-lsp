#include "engine/plugin/store.hpp"

#include "engine/core/error.hpp"
#include "engine/plugin/tree.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::plugin {
namespace {

// The lockfile is checked in and can be edited by hand. Reject a duplicate
// selector at the load seam, with the value and the fix, before a workspace
// registry claims one (ADR 0020: ids and grammar names are different spaces).
void reject_collision(const std::string& lockfile, std::string_view kind, std::string_view value,
                      const Plugin& first, const Plugin& second) {
    throw core::ConfigError(lockfile,
                            "plugins '" + first.origin + "' and '" + second.origin +
                                "' both declare " + std::string(kind) + " '" + std::string(value) +
                                "'",
                            "give each plugin its own value in ulsp.lock; a " + std::string(kind) +
                                " is not a compiled grammar id");
}

} // namespace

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

std::vector<Plugin> load_locked_plugins(const std::filesystem::path& workspace_root,
                                        const std::filesystem::path& store,
                                        const LoadOptions& options) {
    std::vector<Plugin> out;
    const std::optional<Lockfile> lock = load_lockfile(workspace_root);
    if (!lock.has_value()) {
        return out;
    }
    const std::string lockfile = (workspace_root / "ulsp.lock").generic_string();
    std::map<std::string, std::size_t> languages;
    std::map<std::string, std::size_t> grammars;
    auto claim = [&](std::map<std::string, std::size_t>& seen, const std::string& value,
                     const Plugin& plugin, std::string_view kind) {
        const auto [it, inserted] = seen.emplace(value, out.size());
        if (!inserted) {
            reject_collision(lockfile, kind, value, out[it->second], plugin);
        }
    };
    for (const LockedPlugin& pin : lock->plugins) {
        Plugin plugin = load_stored_plugin(store, pin, options, lockfile);
        for (const auto& lang : plugin.manifest.languages) {
            if (lang.id.empty()) {
                throw core::ConfigError(plugin.origin + " plugin.lua",
                                        "a declared language has no id",
                                        "give every language an id distinct from other plugins"
                                        " in this workspace; grammar ids are separate");
            }
            claim(languages, lang.id, plugin, "language id");
        }
        if (const auto* official = std::get_if<OfficialGrammar>(&plugin.manifest.grammar)) {
            if (official->id.empty()) {
                throw core::ConfigError(plugin.origin + " plugin.lua", "grammar.official is empty",
                                        "name a grammar compiled into this engine");
            }
            claim(grammars, official->id, plugin, "grammar id");
        }
        out.push_back(std::move(plugin));
    }
    return out;
}

} // namespace ulsp::plugin
