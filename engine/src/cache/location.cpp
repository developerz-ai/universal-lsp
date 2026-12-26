#include "engine/cache/location.hpp"

#include "engine/cache/ulix.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/version.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <system_error>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;

std::optional<std::string> env(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        return std::nullopt;
    }
    return std::string(value);
}

/// How many of the name's characters stand for the workspace root.
constexpr std::size_t root_digits = 16;

bool version_character(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' ||
           c == '-' || c == '+';
}

} // namespace

CacheEnv cache_env_from_environment() {
    return {env("XDG_CACHE_HOME"), env("HOME"), env("LOCALAPPDATA")};
}

fs::path plugin_store(const CacheEnv& env) {
    return cache_base(env) / "plugins";
}

fs::path cache_base(const CacheEnv& e) {
#if defined(_WIN32)
    if (e.local_app_data) {
        return fs::path(*e.local_app_data) / "ulsp";
    }
#endif
    if (e.xdg_cache_home && fs::path(*e.xdg_cache_home).is_absolute()) {
        return fs::path(*e.xdg_cache_home) / "ulsp";
    }
    if (e.home) {
        return fs::path(*e.home) / ".cache" / "ulsp";
    }
    throw core::ConfigError("cache::cache_base", "neither XDG_CACHE_HOME nor HOME is set",
                            "set XDG_CACHE_HOME to a writable absolute directory");
}

fs::path cache_dir_for(const fs::path& root, const CacheEnv& e) {
    std::error_code ec;
    const fs::path real = fs::canonical(root, ec);
    if (ec) {
        throw core::IoError("cache::cache_dir_for",
                            "cannot resolve workspace root '" + root.string() +
                                "': " + ec.message(),
                            "pass an existing directory");
    }
    std::array<char, root_digits + 1> hex{};
    std::snprintf(hex.data(), hex.size(), "%016llx",
                  static_cast<unsigned long long>(core::hash64(real.generic_string())));
    return cache_base(e) / (std::string(hex.data(), root_digits) + "-" + version_string() + "-f" +
                            std::to_string(ulix_format));
}

std::optional<CacheName> parse_cache_name(std::string_view name) {
    CacheName out;
    out.root = name.substr(0, root_digits);
    if (out.root.size() != root_digits ||
        out.root.find_first_not_of("0123456789abcdef") != std::string::npos) {
        return std::nullopt;
    }
    if (name.size() == root_digits) {
        return out; // an engine from before 1.0
    }
    // "-<version>-f<format>", read from its end: a version may hold a '-'.
    const std::string_view rest = name.substr(root_digits);
    const auto last = rest.rfind("-f");
    if (!rest.starts_with('-') || last == std::string_view::npos || last < 2) {
        return std::nullopt;
    }
    const std::string_view version = rest.substr(1, last - 1);
    const std::string_view format = rest.substr(last + 2);
    const auto [end, ec] =
        std::from_chars(format.data(), format.data() + format.size(), out.format);
    if (ec != std::errc{} || end != format.data() + format.size() || out.format == 0 ||
        !std::ranges::all_of(version, version_character)) {
        return std::nullopt;
    }
    out.engine_version = version;
    return out;
}

std::vector<fs::path> caches_of_other_versions(const fs::path& cache_dir) {
    std::vector<fs::path> out;
    const auto own = parse_cache_name(cache_dir.filename().string());
    if (!own) {
        return out; // a snapshot, a test's directory: no cache of the cache home
    }
    std::error_code ec;
    for (fs::directory_iterator it(cache_dir.parent_path(), ec), end; !ec && it != end;
         it.increment(ec)) {
        const auto name = parse_cache_name(it->path().filename().string());
        if (name && name->root == own->root && it->path().filename() != cache_dir.filename()) {
            out.push_back(it->path());
        }
    }
    std::ranges::sort(out);
    return out;
}

void ensure_private_dir(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        throw core::ConfigError("cache::ensure_private_dir",
                                "cannot create cache directory '" + dir.string() +
                                    "': " + ec.message(),
                                "make its parent writable, or set XDG_CACHE_HOME elsewhere");
    }
#if !defined(_WIN32)
    struct stat st {};

    if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        throw core::ConfigError("cache::ensure_private_dir",
                                "'" + dir.string() + "' is not a directory (or a symlink)",
                                "remove it; ulsp recreates its cache directory");
    }
    if (st.st_uid != ::geteuid()) {
        throw core::ConfigError("cache::ensure_private_dir",
                                "cache directory '" + dir.string() + "' is owned by uid " +
                                    std::to_string(st.st_uid) + ", not by you (uid " +
                                    std::to_string(::geteuid()) + ")",
                                "remove it, or set XDG_CACHE_HOME to a directory you own");
    }
    if ((st.st_mode & 0077U) != 0 && ::chmod(dir.c_str(), 0700) != 0) {
        throw core::ConfigError("cache::ensure_private_dir",
                                "cannot make '" + dir.string() + "' private (mode 0700)",
                                "chmod 700 it yourself");
    }
#endif
}

void require_writable(const fs::path& dir) {
    std::error_code ec;
    fs::path there = dir;
    while (!fs::exists(there, ec) && there.has_relative_path()) {
        there = there.parent_path();
    }
    const std::error_code refused = fs::is_directory(there, ec)
                                        ? core::writing_refused(there)
                                        : std::make_error_code(std::errc::not_a_directory);
    if (refused) {
        throw core::ConfigError(
            "cache::require_writable",
            (there == dir ? "cannot write to" : "cannot create") +
                std::string(" cache directory '") + dir.string() +
                "': " + (there == dir ? "" : "'" + there.string() + "': ") + refused.message(),
            "make '" + there.string() + "' writable, or set XDG_CACHE_HOME to a directory that is");
    }
}

} // namespace ulsp::cache
