#include "engine/core/environment.hpp"

#include "engine/core/error.hpp"
#include "engine/core/nearest.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>

#if !defined(_WIN32)
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <crt_externs.h>
#endif

namespace ulsp::core {
namespace {

constexpr std::array<EnvironmentVariable, 20> variables{{
    {"ULSP_CACHE_TTL", "duration", "7d",
     "delete a workspace cache unused for this long; 0: never by age"},
    {"ULSP_DAEMON_IDLE_EXIT", "duration", "30m",
     "a daemon with no session and nothing loaded exits after this long; 0: never"},
    {"ULSP_MAX_THREADS", "count", "the cores, or the cgroup's CPU limit",
     "at most this many worker threads"},
    {"ULSP_MEMORY_BUDGET", "size", "1/4 RAM or 1/2 cgroup limit, max 4G",
     "loaded workspaces over this unload, the longest unused first"},
    {"ULSP_NO_UPDATE_CHECK", "switch", "unset",
     "never look for a newer release: no automatic update, no notice"},
    {"ULSP_WORKSPACE_GRACE", "duration", "10m",
     "a workspace no session is attached to stays loaded this long"},
    {"ULSP_WORKSPACE_IDLE", "duration", "1h",
     "a workspace no request used for this long unloads, sessions attached or not"},
    {"APPDATA", "path", "~/AppData/Roaming", "Windows: where clients keep their settings"},
    {"CI", "switch", "unset", "never look for a newer release: no automatic update, no notice"},
    {"CODEX_HOME", "path", "~/.codex", "where `ulsp install --client codex` writes"},
    {"DO_NOT_TRACK", "switch", "unset",
     "never look for a newer release: no automatic update, no notice"},
    {"HOME", "path", "", "the base of the defaults below; Windows: USERPROFILE"},
    {"LOCALAPPDATA", "path", "", "Windows: the cache and the state directory"},
    {"SSL_CERT_FILE", "path", "the system's certificates",
     "certificate authorities for `ulsp update` and `ulsp plugin install`"},
    {"USERPROFILE", "path", "", "Windows: the home directory"},
    {"XDG_CACHE_HOME", "path", "~/.cache", "the caches: <this>/ulsp"},
    {"XDG_CONFIG_HOME", "path", "~/.config",
     "git's global ignore file, the client configurations and the systemd units"},
    {"XDG_RUNTIME_DIR", "path", "the temporary directory", "the daemon's socket: <this>/ulsp"},
    {"XDG_STATE_HOME", "path", "~/.local/state",
     "what `ulsp install` wrote and the update settings: <this>/ulsp"},
    {"LISTEN_FDS", "count", "unset",
     "systemd socket activation, with LISTEN_PID and NOTIFY_SOCKET"},
}};

struct Renamed {
    std::string_view old;
    std::string_view now;
};

/// The names of 0.x, each a bare number of milliseconds.
constexpr std::array<Renamed, 3> renamed{{
    {"ULSP_DAEMON_IDLE_EXIT_MS", "ULSP_DAEMON_IDLE_EXIT"},
    {"ULSP_WORKSPACE_GRACE_MS", "ULSP_WORKSPACE_GRACE"},
    {"ULSP_WORKSPACE_IDLE_MS", "ULSP_WORKSPACE_IDLE"},
}};

bool digits(std::string_view text) {
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

const char* const* process_environment() {
#if defined(_WIN32)
    return _environ;
#elif defined(__APPLE__)
    return *_NSGetEnviron();
#else
    return environ;
#endif
}

} // namespace

std::span<const EnvironmentVariable> environment_variables() {
    return variables;
}

std::vector<IgnoredVariable>
ignored_variables(const std::vector<std::pair<std::string, std::string>>& set) {
    std::vector<std::string_view> ours;
    std::string names;
    for (const auto& v : variables) {
        if (v.name.starts_with("ULSP_")) {
            ours.push_back(v.name);
            names.append(names.empty() ? "" : ", ").append(v.name);
        }
    }
    std::vector<IgnoredVariable> out;
    for (const auto& [name, value] : set) {
        if (!name.starts_with("ULSP_") || std::ranges::find(ours, name) != ours.end()) {
            continue;
        }
        std::string advice;
        const auto r = std::ranges::find(renamed, name, &Renamed::old);
        if (r != renamed.end()) {
            const std::string to = value == "0" ? "0" : digits(value) ? value + "ms" : "<n>ms";
            advice.append("set ").append(r->now).append("=").append(to).append(" instead");
        } else if (const auto near = nearest(name, ours)) {
            advice.append("did you mean ").append(*near).append("?");
        } else {
            advice.append("unset ").append(name).append("; ulsp reads ").append(names);
        }
        out.push_back({name, std::move(advice), r != renamed.end()});
    }
    std::ranges::sort(out, {}, &IgnoredVariable::name);
    return out;
}

std::vector<IgnoredVariable> ignored_variables() {
    std::vector<std::pair<std::string, std::string>> set;
    for (const char* const* at = process_environment(); at != nullptr && *at != nullptr; ++at) {
        const std::string_view entry(*at);
        const auto equals = entry.find('=');
        if (entry.starts_with("ULSP_") && equals != std::string_view::npos) {
            set.emplace_back(entry.substr(0, equals), entry.substr(equals + 1));
        }
    }
    return ignored_variables(set);
}

void refuse_renamed_variables() {
    for (const auto& ignored : ignored_variables()) {
        if (ignored.renamed) {
            throw ConfigError("the environment", ignored.name + " is not read any more",
                              ignored.fix);
        }
    }
}

} // namespace ulsp::core
