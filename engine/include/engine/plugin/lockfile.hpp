// `ulsp.lock` — a project's community plugins, each pinned to a commit, checked
// in beside `ulsp.toml` (docs/spec.md §8). Official plugins are compiled in and
// never appear here. The same TOML subset as ulsp.toml:
//
//     version = 1
//
//     [plugin.toy-lang]
//     git = "https://example.com/toy-lang.git"
//     commit = "0123456789abcdef0123456789abcdef01234567"
//
// This is a persisted contract: `version` changes only with a migration.
// Fetching a pinned plugin over git is not here yet — the transport decision is
// the git ADR's (plan 101 slice 21); until then a community plugin is a local
// directory (`load_plugin_dir`).
#ifndef ULSP_ENGINE_PLUGIN_LOCKFILE_HPP
#define ULSP_ENGINE_PLUGIN_LOCKFILE_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::plugin {

struct LockedPlugin {
    std::string name;
    std::string git;    // https:// URL
    std::string commit; // full hex object id: 40 (SHA-1) or 64 (SHA-256) digits
};

struct Lockfile {
    std::vector<LockedPlugin> plugins; // sorted by name
};

/// Throws `ConfigError` naming `source:line`, the key and the fix: an unknown
/// key or table, a missing key, a non-https URL, an abbreviated commit.
Lockfile parse_lockfile(std::string_view text, std::string_view source);

/// `<workspace_root>/ulsp.lock`, or nullopt when the project has none.
std::optional<Lockfile> load_lockfile(const std::filesystem::path& workspace_root);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_LOCKFILE_HPP
