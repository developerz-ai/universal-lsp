// The rules of automatic updates (ADR 0033), as one pure function: which ulsp keeps itself
// up to date, when it looks, and what it may install. Nothing here reads the clock, the
// environment, a file or the network, so every rule is a case of one test.
#ifndef ULSP_ENGINE_UPDATE_AUTO_POLICY_HPP
#define ULSP_ENGINE_UPDATE_AUTO_POLICY_HPP

#include "engine/update/install_location.hpp"
#include "engine/update/release.hpp"
#include "engine/update/state.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::update {

/// Normal interval between requests. Only automatic retries for confirmed sharing contention
/// can bypass it; they still observe release_age.
inline constexpr std::chrono::hours check_interval{24};
/// A release this young waits: a bad one is pulled before it spreads.
inline constexpr std::chrono::hours release_age{24};

/// Why a ulsp leaves itself alone, the first that applies.
enum class Hold : std::uint8_t {
    none,
    development_build, // no release: there is nothing it is an older version of
    container,         // what is written there goes with it; its image is what is updated
    manager,           // npm, Homebrew, ... own the file
    version_directory, // so does whoever keeps a directory for each version (mise, asdf)
    read_only,         // this user may not replace the file
    environment,       // CI, DO_NOT_TRACK, ULSP_NO_UPDATE_CHECK
    turned_off,        // `ulsp update --auto off`
    pinned,            // `ulsp update --version X.Y.Z`
};

/// One word, for `--json`; "" for none.
std::string_view to_string(Hold hold) noexcept;

/// Everything the rules look at.
struct Situation {
    Version current;
    bool release_build = false;
    bool container = false;
    Manager manager = Manager::none;
    bool in_version_directory = false;
    bool writable = false;
    /// The variable that says no; "" when none does.
    std::string opted_out_by;
    UpdateState state;
    WallTime now;
    /// What GitHub answered; empty before it is asked.
    std::vector<Release> releases;
};

struct Decision {
    Hold hold = Hold::none;
    /// It is time to ask GitHub.
    bool check = false;
    /// The release to install, of `Situation::releases`.
    std::optional<Release> install;
    /// The newest release of a later major version: said, never installed.
    std::optional<Version> next_major;
};

Decision decide(const Situation& situation);

/// Whether `check_interval` has passed since `last`. A clock set back a little is "asked
/// lately", one set back further than that is not.
bool check_due(const std::optional<WallTime>& last, WallTime now);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_AUTO_POLICY_HPP
