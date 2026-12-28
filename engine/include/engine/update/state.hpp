// What ulsp remembers about updating itself, in `<state dir>/update.json`: what a person
// chose (`ulsp update --auto|--notice|--version|--rollback`) and what the last look for a
// release came to.
//
// The file outlives a version both ways, as `ulsp update --rollback` puts an older binary
// back on it: a key that is not there means what it meant before there was one, and one this
// version does not know stays. 1.0.0 has only `notice` and `last_check`, reads past the
// others, and drops them when it writes.
#ifndef ULSP_ENGINE_UPDATE_STATE_HPP
#define ULSP_ENGINE_UPDATE_STATE_HPP

#include "engine/core/error.hpp"
#include "engine/update/release.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::update {

using WallTime = std::chrono::system_clock::time_point;

struct UpdateState {
    /// `--notice on`.
    bool notice = false;
    /// When GitHub was last asked for the newest release, by the notice or by an automatic
    /// update; written before the request.
    std::optional<WallTime> last_check;
    /// Automatic checks in a row that did not come to their end, the one under way among them: it
    /// may never come back.
    std::uint32_t failures = 0;
    /// False after `--auto off`.
    bool automatic = true;
    /// `--version X.Y.Z`: a person wants this one.
    std::optional<Version> pinned;
    /// A person rolled back from this one.
    std::optional<Version> skipped;
    /// What the last automatic check came to, in words.
    std::string last_result;
    /// A release of a later major version that check saw: never installed by itself.
    std::optional<Version> next_major;

    struct Update {
        Version from;
        Version to;
        WallTime at;

        bool operator==(const Update&) const = default;
    };

    /// The last automatic update.
    std::optional<Update> last_update;

    bool operator==(const UpdateState&) const = default;
};

/// `$XDG_STATE_HOME/ulsp`, else `~/.local/state/ulsp`; `%LOCALAPPDATA%\ulsp` on Windows.
core::Result<std::filesystem::path> state_dir();

/// `<dir>/update.json`, for a sentence.
std::filesystem::path state_file(const std::filesystem::path& dir);

/// A missing file is the default state; one that does not say what it should is an error
/// naming it: a choice in it that cannot be read must not pass for none.
core::Result<UpdateState> load_state(const std::filesystem::path& dir);

/// Applies `change` to what is there and writes that, as one step for every ulsp of this
/// user: a session and a person may both be at it. Atomic; writes nothing when nothing
/// changed. The state as it is then.
core::Result<UpdateState> change_state(const std::filesystem::path& dir,
                                       const std::function<void(UpdateState&)>& change);

/// `2026-12-25T06:30:00Z`.
std::string utc_text(WallTime time);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_STATE_HPP
