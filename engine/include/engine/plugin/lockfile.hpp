// `ulsp.lock` — a project's community plugins, each pinned to a commit and a
// content hash, checked in beside `ulsp.toml` (docs/spec.md §8, ADR 0018).
// Official plugins are compiled in and never appear here. The same TOML subset
// as ulsp.toml:
//
//     version = 2
//
//     [plugin.toy-lang]
//     git = "https://example.com/toy-lang.git"
//     ref = "v1.2.0"
//     commit = "0123456789abcdef0123456789abcdef01234567"
//     content = "sha256:<64 hex>"
//
// This is a persisted contract (docs/plugins/distribution.md): `version`
// changes only with a migration. Version 1 held `git` and `commit` only; it is
// still read, each pin with an empty `content`, and `ulsp plugin install`
// rewrites it as version 2 by fetching every pin at its commit. `ulsp plugin install` writes it
// (engine/install/plugin_install.hpp); a serving process only reads it
// (store.hpp) and never fetches.
#ifndef ULSP_ENGINE_PLUGIN_LOCKFILE_HPP
#define ULSP_ENGINE_PLUGIN_LOCKFILE_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::plugin {

/// The lockfile's name, at the workspace root beside ulsp.toml.
inline constexpr std::string_view lockfile_name = "ulsp.lock";

struct LockedPlugin {
    std::string name;
    std::string git;    // https:// URL (http:// to a loopback host only)
    std::string ref;    // what `commit` was resolved from: a tag, a branch, HEAD or a commit id
    std::string commit; // full hex object id: 40 (SHA-1) or 64 (SHA-256) digits
    /// "sha256:<64 hex>" of the plugin's files (distribution.md). Empty: a
    /// version 1 pin, which nothing loads until it is migrated.
    std::string content;
};

struct Lockfile {
    std::vector<LockedPlugin> plugins; // sorted by name
};

/// Throws `ConfigError` naming `source:line`, the key and the fix: an unknown
/// key or table, a missing key, a non-https URL, an abbreviated commit, a
/// content hash that is not sha256.
Lockfile parse_lockfile(std::string_view text, std::string_view source);

/// The version 2 file `parse_lockfile` reads back as `lock`: plugins in name
/// order, one byte sequence per value, so a re-run writes no diff. Throws
/// `ConfigError` when a value is one the format cannot hold — a version 1 pin
/// (no content hash) included.
std::string render_lockfile(const Lockfile& lock);

/// Whether `url` may be a plugin's `git`: https anywhere, plain http only to
/// this machine (what the fetch itself allows, update/http_wire.hpp), a host
/// that is a host (`name[:digits]`, never `user:password`), and no
/// credentials, query or fragment — the value is checked in.
bool is_source_url(std::string_view url) noexcept;

/// `text` for an error message, when `text` is a URL that was refused:
/// `<scheme>://<host>/<redacted>` when the text starts with http(s)://, holds
/// no `@` at all and has a dotted host name (or localhost, or an IPv6
/// literal) — and `<redacted>` alone in every other case. Nothing else of a
/// refused URL is ever echoed: not the port, path, query or fragment.
std::string redacted_url(std::string_view text);

/// Whether `ref` may be a plugin's `ref`: 1-255 letters, digits and `. _ - / +`,
/// with no `..`, no `//`, no leading `/` or `-` and no trailing `/`.
bool is_ref_name(std::string_view ref) noexcept;

/// Whether `text` is a full lowercase hex object id (40 or 64 digits).
bool is_commit_id(std::string_view text) noexcept;

/// `<workspace_root>/ulsp.lock`, or nullopt when the project has none.
std::optional<Lockfile> load_lockfile(const std::filesystem::path& workspace_root);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_LOCKFILE_HPP
