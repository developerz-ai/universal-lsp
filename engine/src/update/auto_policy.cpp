#include "engine/update/auto_policy.hpp"

#include <algorithm>

namespace ulsp::update {
namespace {

Hold hold_of(const Situation& s) {
    if (!s.release_build) {
        return Hold::development_build;
    }
    if (s.container) {
        return Hold::container;
    }
    if (s.manager != Manager::none) {
        return Hold::manager;
    }
    if (s.in_version_directory) {
        return Hold::version_directory;
    }
    if (!s.writable) {
        return Hold::read_only;
    }
    if (!s.opted_out_by.empty()) {
        return Hold::environment;
    }
    if (!s.state.automatic) {
        return Hold::turned_off;
    }
    return s.state.pinned ? Hold::pinned : Hold::none;
}

} // namespace

std::string_view to_string(Hold hold) noexcept {
    switch (hold) {
    case Hold::none:
        return "";
    case Hold::development_build:
        return "development_build";
    case Hold::container:
        return "container";
    case Hold::manager:
        return "manager";
    case Hold::version_directory:
        return "version_directory";
    case Hold::read_only:
        return "read_only";
    case Hold::environment:
        return "environment";
    case Hold::turned_off:
        return "turned_off";
    case Hold::pinned:
        return "pinned";
    }
    return "";
}

std::chrono::hours wait_after(std::uint32_t failures) {
    if (failures == 0) {
        return check_interval;
    }
    std::chrono::hours wait = first_retry;
    for (; failures > 1 && wait < check_interval; --failures) {
        wait *= 4;
    }
    return std::min(wait, check_interval);
}

bool check_due(const std::optional<WallTime>& last, WallTime now, std::chrono::hours wait) {
    return !last || now - *last >= wait || *last - now > wait;
}

Decision decide(const Situation& s) {
    Decision out;
    out.hold = hold_of(s);
    if (out.hold != Hold::none) {
        return out;
    }
    out.check = check_due(s.state.last_check, s.now, wait_after(s.state.failures));
    // Newer than what a person rolled back from as well: they did not ask for the one between.
    const Version floor = s.state.skipped ? std::max(s.current, *s.state.skipped) : s.current;
    for (const Release& release : s.releases) {
        const bool stable = !release.prerelease && release.version.prerelease.empty();
        if (!stable || !release.published || s.now - *release.published < release_age) {
            continue;
        }
        if (release.version.major > s.current.major) {
            if (!out.next_major || release.version > *out.next_major) {
                out.next_major = release.version;
            }
        } else if (release.version.major == s.current.major && release.version > floor &&
                   (!out.install || release.version > out.install->version)) {
            out.install = release;
        }
    }
    return out;
}

} // namespace ulsp::update
