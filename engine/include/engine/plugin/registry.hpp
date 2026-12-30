// Every loaded plugin, scoped by language id, file name, extension and shebang.
// Immutable once built, so any thread may read it without a lock.
//
// Callbacks: each worker thread owns ONE Lua state holding every plugin with callbacks
// of the registry it last served (thread_local; Lua states are not thread-safe).
// The first call on a thread runs each such plugin.lua there and pins its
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
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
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
    /// Callback runs out of CPU time after which a plugin is called no more. Its
    /// instructions ran out long before in any honest plugin, and each such run
    /// holds a worker for `Budget::cpu_time`.
    static constexpr std::uint32_t max_cpu_overruns = 8;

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
    /// this thread's Lua state, within its budget.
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
    std::vector<std::array<core::CounterId, 3>> counters_;         // calls, budget_exceeded, errors
    mutable std::vector<std::atomic<std::uint32_t>> cpu_overruns_; // [plugin]
};

/// What `ulsp plugin check <dir>` prints on success.
struct CheckReport {
    std::string name;
    std::string version;
    std::string description;
    std::vector<std::string> languages;
    std::vector<std::string_view> queries; // kinds present
    /// What it uses that a minor release may change: schema keys, and
    /// `route_captures_note` and `value_captures_note` when a query has one of those.
    std::vector<std::string_view> provisional;
    std::size_t callbacks = 0;
};

inline constexpr std::string_view route_captures_note = "route captures (@route.*)";
inline constexpr std::string_view value_captures_note =
    "value captures (@binding, @scope.pattern, @reference.skip.unowned, reference.receiver, "
    "@receiver.interface, @definition.method.delegated)";

/// The full load a daemon does — schema, rules, grammar, and pinning every
/// callback on a fresh state — for one plugin dir. Throws `PluginError` naming
/// the key and fix on the first problem.
CheckReport check_plugin_dir(const std::filesystem::path& dir, const LoadOptions& options);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_REGISTRY_HPP
