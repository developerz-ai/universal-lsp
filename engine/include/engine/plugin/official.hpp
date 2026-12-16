// The official plugins: every plugins/<dir>/ of this repository, compiled into
// the binary file by file (cmake/EmbedPlugins.cmake). Loading one runs its
// plugin.lua and validates its tables; its files can be read without that.
#ifndef ULSP_ENGINE_PLUGIN_OFFICIAL_HPP
#define ULSP_ENGINE_PLUGIN_OFFICIAL_HPP

#include "engine/plugin/manifest.hpp"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::plugin {

/// One file of an official plugin; both views live as long as the process.
struct OfficialFile {
    std::string_view path; // relative to the plugin dir
    std::string_view bytes;
};

struct OfficialPlugin {
    std::string_view dir; // plugins/<dir>
    std::span<const OfficialFile> files;
};

/// Every official plugin, by directory name.
std::span<const OfficialPlugin> official_plugins() noexcept;

/// The text of plugins/<dir>/<path>. Throws `InvariantError` when the binary holds no
/// such file.
std::string_view official_file(std::string_view dir, std::string_view path);

/// Loads plugins/<dir>/. Throws `PluginError` when it does not load, `InvariantError`
/// when there is no such official plugin.
Plugin load_official_plugin(std::string_view dir, const LoadOptions& options);

/// Every official plugin, loaded.
std::vector<Plugin> load_official_plugins(const LoadOptions& options);

/// How many official plugins this process has loaded so far, repeats included: each one
/// runs a plugin.lua, which is what loading on first use is there to avoid.
std::size_t official_plugin_loads() noexcept;

/// The official plugin file that reads exactly `text`, as the binary holds it;
/// empty when none does.
std::string_view official_text(std::string_view text);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_OFFICIAL_HPP
