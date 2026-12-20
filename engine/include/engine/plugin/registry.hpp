// Every loaded plugin, scoped by language id, file name, extension and shebang.
// Immutable once built, so any thread may read it without a lock.
//
// Callbacks: each worker thread owns ONE Lua state holding every plugin of the
// registry it last served (thread_local; Lua states are not thread-safe).
// The first call on a thread runs each plugin.lua there and pins its
// functions; later calls reuse them. A callback that overruns its budget
// returns `BudgetExceeded` — the construct is "unknown" — and bumps the
// plugin's `budget_exceeded` counter, which `status` reports by plugin name.
#ifndef ULSP_ENGINE_PLUGIN_REGISTRY_HPP
#define ULSP_ENGINE_PLUGIN_REGISTRY_HPP

#include "engine/core/error.hpp"
#include "engine/core/metrics.hpp"
#include "engine/plugin/lua_state.hpp"
#include "engine/plugin/manifest.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::plugin {

struct LanguageMatch {
    const Plugin* plugin = nullptr;
    const LanguageSpec* language = nullptr;
};

struct PluginStats {
    std::uint64_t calls = 0;
    std::uint64_t budget_exceeded = 0;
    std::uint64_t errors = 0;
};

class Registry {
public:
    /// Throws `PluginError` naming both origins when two plugins claim the same
    /// plugin name, language id, file name or extension.
    explicit Registry(std::vector<Plugin> plugins, const Budget& budget = {});

    std::span<const Plugin> plugins() const noexcept { return plugins_; }

    std::optional<LanguageMatch> for_language(std::string_view id) const;

    /// By exact file name first, then the longest extension: "x.d.ts" tries
    /// ".d.ts" before ".ts". `path` may carry directories ('/'-separated).
    std::optional<LanguageMatch> for_path(std::string_view path) const;

    /// By a `#!` first line: "#!/usr/bin/env lua5.4" matches shebang "lua".
    std::optional<LanguageMatch> for_shebang(std::string_view first_line) const;

    /// Invokes `callback` of `plugin` (which must belong to this registry) on
    /// this thread's Lua state, within the instruction budget.
    core::Result<Value> call(const Plugin& plugin, CallbackRef callback,
                             std::span<const Value> args) const;

    PluginStats stats(const Plugin& plugin) const;

    /// Loads every plugin into this thread's state now instead of on the first
    /// call. Throws what pinning throws.
    void warm_this_thread() const;

private:
    struct Location {
        std::uint32_t plugin;
        std::uint32_t language;
    };

    std::optional<LanguageMatch> at(Location where) const;
    std::size_t index_of(const Plugin& plugin) const;
    void claim(std::map<std::string, Location, std::less<>>& index, const std::string& key,
               Location where, std::string_view what);

    std::uint64_t id_;
    Budget budget_;
    std::vector<Plugin> plugins_;
    std::map<std::string, Location, std::less<>> by_id_;
    std::map<std::string, Location, std::less<>> by_filename_;
    std::map<std::string, Location, std::less<>> by_extension_;
    std::map<std::string, Location, std::less<>> by_shared_extension_;
    std::vector<std::pair<std::string, Location>> by_shebang_;
    mutable core::Metrics metrics_;
    std::vector<std::array<core::CounterId, 3>> counters_; // calls, budget_exceeded, errors
};

/// What `ulsp plugin check <dir>` prints on success.
struct CheckReport {
    std::string name;
    std::string version;
    std::vector<std::string> languages;
    std::vector<std::string_view> queries; // kinds present
    std::size_t callbacks = 0;
};

/// The full load a daemon does — schema, rules, grammar, and pinning every
/// callback on a fresh state — for one plugin dir. Throws `PluginError` naming
/// the key and fix on the first problem.
/// Install the bridge that lets analysis::resolve call a plugin's callback
/// import resolver. Idempotent; call once when the daemon starts. After this,
/// `resolve_import` runs the Lua callback of whichever registry last called
/// `Registry::call` on the current thread (bound_state is thread-local), so a
/// request served on any worker thread gets that worker's loaded plugins.
void install_callback_bridge();

/// Make a workspace's registry reachable by its plugin names, so the bridge
/// can run their callbacks on daemon requests. The entries are weak: the
/// shared LanguageRegistry built alongside owns the strong reference.
void publish_callback_registry(const std::shared_ptr<const Registry>& registry);

CheckReport check_plugin_dir(const std::filesystem::path& dir, const LoadOptions& options);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_REGISTRY_HPP
