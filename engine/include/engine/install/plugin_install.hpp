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
//      and hash to its pin;
//   4. stage the new ulsp.lock beside the old one;
//   5. move the staged trees into the store;
//   6. rename the staged lockfile over ulsp.lock.
// If step 6 fails the store holds trees no lockfile names: harmless, and the
// same command run again finds them there.
//
// Every function throws a `core::Error` naming the plugin and the fix:
// `ConfigError` (usage, lockfile, a busy project), `IoError` (fetch, disk),
// `IntegrityError` (the bytes are not what was pinned), `PluginError` (the
// plugin is invalid).
#ifndef ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP
#define ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP

#include "engine/core/error.hpp"
#include "engine/install/plugin_source.hpp"
#include "engine/plugin/manifest.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ulsp::install {

/// The body of a 200 response to GET `url`, redirects followed. The command
/// line passes `http_fetch()` (plugin_command.hpp); tests pass a table.
using Fetch = std::function<core::Result<std::string>(const std::string& url)>;

struct PluginEnv {
    std::filesystem::path root;  // the workspace: holds ulsp.lock
    std::filesystem::path store; // plugin/store.hpp
    Fetch fetch;
    plugin::LoadOptions options;
};

/// The file whose exclusive lock is the project's lease: in the store, named
/// by the project root, so nothing is added to the checkout.
std::filesystem::path plugin_lease_path(const PluginEnv& env);

/// Fetches `source`, validates it, stores it and pins it under its manifest's
/// name; a plugin already pinned from the same URL is re-pinned to this ref.
/// Refuses a commit that is already pinned with other content. Returns the
/// line to print.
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

/// One line per pin: name, ref, commit, and whether the store holds it
/// (`installed`), lacks it (`missing`), holds other bytes (`modified`), or
/// the pin is a version 1 pin (`unmigrated`).
std::string list_plugins(const PluginEnv& env);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_INSTALL_HPP
