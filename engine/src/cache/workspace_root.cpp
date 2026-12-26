#include "engine/cache/workspace_root.hpp"

#include "engine/cache/marker.hpp"
#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <system_error>

namespace ulsp::cache {

namespace fs = std::filesystem;

namespace {

bool is_repository(const fs::path& dir) {
    std::error_code ec;
    const auto git = fs::symlink_status(dir / ".git", ec);
    return fs::is_directory(git) || fs::is_regular_file(git);
}

bool has_marker(const fs::path& dir) {
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(marker_path(dir), ec));
}

/// Whether canonical `dir` is the user's home: `$HOME`, or on Windows, where few programs
/// have that, what `%LOCALAPPDATA%` is in.
bool is_home(const fs::path& dir, const CacheEnv& env) {
    fs::path profile;
    if (env.local_app_data) {
        profile = fs::path(*env.local_app_data).parent_path().parent_path();
    }
    for (const fs::path& home : {fs::path(env.home.value_or("")), profile}) {
        std::error_code ec;
        if (!home.empty() && fs::weakly_canonical(home, ec) == dir) {
            return true;
        }
    }
    return false;
}

/// What every system has at the same place. What is below one is no concern of this list:
/// `/usr/src/app`, `/opt/app` and `/home/app/src` hold projects.
bool is_system_directory(const fs::path& dir) {
#if defined(_WIN32)
    constexpr std::array<std::string_view, 5> names{"program files", "program files (x86)",
                                                    "programdata", "users", "windows"};
    std::string name = core::path_to_utf8(dir.filename());
    std::ranges::transform(name, name.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return dir.parent_path() == dir.root_path() && std::ranges::find(names, name) != names.end();
#else
    constexpr std::array<std::string_view, 35> paths{
        "/Applications", "/Library",   "/System", "/Users",    "/Volumes", "/bin",
        "/boot",         "/dev",       "/etc",    "/home",     "/lib",     "/lib64",
        "/media",        "/mnt",       "/nix",    "/opt",      "/private", "/private/tmp",
        "/private/var",  "/proc",      "/root",   "/run",      "/sbin",    "/snap",
        "/sys",          "/tmp",       "/usr",    "/usr/bin",  "/usr/lib", "/usr/lib64",
        "/usr/local",    "/usr/share", "/var",    "/var/home", "/var/lib"};
    // Some are links to one of the same name: `/etc` to `/private/etc` on macOS, `/sbin` to
    // `/usr/sbin` on most of Linux. Only such a one is looked at.
    return std::ranges::any_of(paths, [&](std::string_view each) {
        const fs::path path(each);
        std::error_code ec;
        return dir == path || (dir.filename() == path.filename() && fs::is_symlink(path, ec) &&
                               fs::canonical(path, ec) == dir);
    });
#endif
}

} // namespace

std::optional<NoProject> no_project_in(const fs::path& dir, const CacheEnv& env) {
    const std::string what = dir == dir.root_path()     ? "the root of the filesystem"
                             : is_home(dir, env)        ? "your home directory"
                             : is_system_directory(dir) ? "a system directory"
                                                        : "";
    std::error_code ec;
    if (what.empty() || is_repository(dir) || has_marker(dir) ||
        fs::is_regular_file(dir / "ulsp.toml", ec) ||
        fs::is_regular_file(dir / ".ulsp/config.toml", ec)) {
        return std::nullopt;
    }
    const std::string named = core::path_text(dir);
    return NoProject{named + " is " + what +
                         ", not a project: ulsp does not index it, which would read every file "
                         "below it",
                     "name the directory of a project (projectPath in a tool call, --root on the "
                     "command line) or start the session inside one; if the project is in " +
                         named + " itself, put an ulsp.toml there, an empty one will do"};
}

std::string WorkspaceRoot::note() const {
    switch (by) {
    case By::itself:
        return {};
    case By::index:
        return "the workspace is " + core::path_text(root) +
               ", the nearest directory above with an index";
    case By::repository:
        return "the workspace is " + core::path_text(root) + ", the top of this repository";
    }
    return {};
}

WorkspaceRoot workspace_root_of(const fs::path& dir,
                                const std::function<bool(const fs::path&)>& owned) {
    using By = WorkspaceRoot::By;
    std::error_code ec;
    const fs::path start = fs::weakly_canonical(dir, ec);
    if (ec || !fs::exists(start, ec)) {
        return {dir, By::itself}; // whoever opens it says what is wrong with it
    }
    for (fs::path at = start; at == start || owned(at); at = at.parent_path()) {
        const auto is = [&](By by) { return WorkspaceRoot{at, at == start ? By::itself : by}; };
        if (has_marker(at)) {
            return is(By::index);
        }
        if (is_repository(at)) {
            return is(By::repository);
        }
        if (!at.has_relative_path()) {
            break;
        }
    }
    return {start, By::itself};
}

} // namespace ulsp::cache
