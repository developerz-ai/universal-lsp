// `ulsp plugin install | update | remove | list`: community plugins from git
// forges, pinned in `<root>/ulsp.lock` to a commit and a content hash, kept in
// the plugin store (ADR 0018, docs/plugins/distribution.md).
//
// Only these commands fetch. A command that changes anything works in this
// order, and a failure at any step before the last leaves the store and the
// lockfile as they were:
//   1. take the project's lease (one mutating command per project at a time);
//   2. fetch and stage every tree it needs, and load each exactly as the
//      daemon will — schema, rules, callbacks;
//   3. check the resulting set of pins together with the official plugins
//      (names, language ids, extensions); every other pin must be in the store
//      and hash to its pin. One for another version of ulsp is a warning in what
//      the command prints: refusing would let two such pins hold each other;
//   4. hash every store directory a staged tree would land on, if it exists;
//   5. stage the new ulsp.lock beside the old one;
//   6. move the staged trees into the store, one rename each;
//   7. rename the staged lockfile over ulsp.lock.
// Steps 1-5 change nothing but staging directories. If a rename of step 6 or 7
// fails (a full disk, a permission lost mid-command), ulsp.lock is the old one
// and the store may hold the trees already moved: named by their content
// hash, referenced by no lockfile, harmless, and found there by the same
// command run again.
//
// Every function throws a `core::Error` naming the plugin and the fix:
// `ConfigError` (what the caller asked for; `ProjectNotReady`: the project), `IoError`
// (fetch, disk),
// `IntegrityError` (the bytes are not what was pinned), `PluginError` (the
// plugin is invalid).
#ifndef ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP
#define ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP

#include "engine/core/error.hpp"
#include "engine/install/plugin_source.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/manifest.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::install {

/// The project is not one a plugin command can work on, whatever it was asked: its
/// ulsp.lock is missing, wrong or of version 1, or another command holds the lease.
class ProjectNotReady final : public core::ConfigError {
public:
    using core::ConfigError::ConfigError;
};

/// The body of a 200 response to GET `url`, redirects followed. The command
/// line passes `http_fetch()` (plugin_command.hpp); tests pass a table.
using Fetch = std::function<core::Result<std::string>(const std::string& url)>;

struct PluginEnv {
    std::filesystem::path root;  // the workspace: holds ulsp.lock
    std::filesystem::path store; // plugin/store.hpp
    Fetch fetch;
    plugin::LoadOptions options;
};

/// The file whose exclusive lock is the project's lease:
/// `<root>/.ulsp/plugin.lease`, beside the lockfile it guards, so two commands
/// on one checkout contend on it whatever cache directory each runs with.
/// `.ulsp/` ignores itself in git (ADR 0014).
std::filesystem::path plugin_lease_path(const PluginEnv& env);

/// Fetches `source`, validates it, stores it and pins it under its manifest's
/// name; a plugin already pinned from the same URL is re-pinned to this ref.
/// A repository is one pin: its commit, if already pinned, must still serve
/// the pinned content, and its manifest must still carry the pinned name —
/// both checked by repository URL, not by what the fetched manifest calls
/// itself. Returns the line to print.
std::string install_plugin(const PluginEnv& env, const PluginSource& source);

/// Makes the store hold every plugin ulsp.lock pins: fetches the missing ones
/// by commit and refuses any whose content hash is not the pinned one. Fetches
/// nothing when the store is complete. Writes ulsp.lock only to migrate a
/// version 1 file: each of its pins is fetched at its commit and gains the
/// content hash of what the forge served.
std::string restore_plugins(const PluginEnv& env);

/// Resolves each pin's `ref` again (`name` empty: every pin) and moves the pin
/// when it names a new commit. A pin whose ref is a commit id never moves.
std::string update_plugins(const PluginEnv& env, std::string_view name);

/// Takes `name` out of ulsp.lock. The store is shared between projects and is
/// left alone.
std::string remove_plugin(const PluginEnv& env, std::string_view name);

/// A pin of ulsp.lock, and whether the store holds it (`installed`), lacks it
/// (`missing`), holds other bytes (`modified`) or a plugin for another version of
/// ulsp (`refused`), or it is a version 1 pin (`unmigrated`).
struct PinnedPlugin {
    plugin::LockedPlugin pin;
    std::string state;
};

/// Every pin, in the lockfile's order; empty without a lockfile.
std::vector<PinnedPlugin> pinned_plugins(const PluginEnv& env);

/// One line per pin: name, ref, commit, state and URL.
std::string list_plugins(const PluginEnv& env);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP
