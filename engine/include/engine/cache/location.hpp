// Where a workspace's cache lives (ADR 0014): outside the repo, keyed by the
// realpath of the root and by the engine that wrote it, private to the user.
//
//   $XDG_CACHE_HOME/ulsp/<xxh3-64(realpath root), 16 hex>-<engine version>-f<ulix_format>/
//   (else ~/.cache/ulsp/...; %LOCALAPPDATA%\ulsp\... on Windows)
//
// The version is in the name because nothing in a cache outlives it: every
// language's extractor version hashes it. Two versions on one repository would
// otherwise rebuild each other's index on every start. The format is there for
// two builds of one version (a development tree beside a release). An engine
// from before 1.0 wrote `<16 hex>/`, and its sweep looks at no other name.
//
// Mode 0700, owner checked on open: a directory owned by someone else is
// refused with its path and the fix — another user's cache is never read.
#ifndef ULSP_ENGINE_CACHE_LOCATION_HPP
#define ULSP_ENGINE_CACHE_LOCATION_HPP

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cache {

/// The values the location depends on, read from the environment by
/// `from_environment` and injected in tests.
struct CacheEnv {
    std::optional<std::string> xdg_cache_home;
    std::optional<std::string> home;
    std::optional<std::string> local_app_data; // Windows
};

CacheEnv cache_env_from_environment();

/// `<cache home>/ulsp`. Throws ConfigError when neither variable is set.
std::filesystem::path cache_base(const CacheEnv& env);

/// `<cache base>/plugins`: the plugin store every project's `ulsp.lock` pins
/// into (ADR 0018). Pure: creates nothing.
std::filesystem::path plugin_store(const CacheEnv& env);

/// This engine's cache directory for workspace `root` (made canonical here).
/// Pure: creates nothing.
std::filesystem::path cache_dir_for(const std::filesystem::path& root, const CacheEnv& env);

/// What a cache directory's name says.
struct CacheName {
    /// The 16 hex digits that stand for the workspace root.
    std::string root;
    /// The engine that wrote it; "" for one from before 1.0, whose name did not say.
    std::string engine_version;
    /// Its `ulix_format`; 0 when the name does not say.
    std::uint32_t format = 0;
};

/// nullopt for a name no engine gives a cache directory.
std::optional<CacheName> parse_cache_name(std::string_view name);

/// The caches other engine versions keep for the workspace of `cache_dir`, sorted.
std::vector<std::filesystem::path> caches_of_other_versions(const std::filesystem::path& cache_dir);

/// Creates `dir` (and parents) mode 0700 if absent; verifies it is a
/// directory owned by this user and not group/other writable. Throws
/// ConfigError naming the path and the fix.
void ensure_private_dir(const std::filesystem::path& dir);

/// Throws a ConfigError that names the directory and the fix unless `dir`, or, where it is not
/// there yet, the nearest parent that is, can be written to. Makes nothing: for who is about
/// to start something that would fail out of sight, and for `ulsp doctor`.
void require_writable(const std::filesystem::path& dir);

/// The file names inside a cache directory.
inline constexpr const char* index_file = "index.ulix";
inline constexpr const char* log_file = "ulsp.log";

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_LOCATION_HPP
