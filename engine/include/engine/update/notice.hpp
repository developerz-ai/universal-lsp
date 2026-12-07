// The opt-in "a newer ulsp exists" notice (ADR 0016): off by default, never
// from `serve`, never in CI or under DO_NOT_TRACK / ULSP_NO_UPDATE_CHECK, only
// to a terminal, at most once a day. The policy is one pure function so every
// rule is a unit test; the clock is injected.
#ifndef ULSP_ENGINE_UPDATE_NOTICE_HPP
#define ULSP_ENGINE_UPDATE_NOTICE_HPP

#include "engine/core/error.hpp"

#include <chrono>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::update {

/// Persisted in `<state dir>/update.json`.
struct UpdateState {
    bool notice = false;
    std::optional<std::chrono::system_clock::time_point> last_check;
};

/// `$XDG_STATE_HOME/ulsp`, else `~/.local/state/ulsp`; `%LOCALAPPDATA%\ulsp` on Windows.
core::Result<std::filesystem::path> state_dir();

/// A missing file is the default state; a corrupt one is an error naming it.
core::Result<UpdateState> load_state(const std::filesystem::path& dir);

/// Atomic: written beside, then renamed over.
core::Result<std::monostate> save_state(const std::filesystem::path& dir, const UpdateState& state);

struct NoticeInputs {
    /// argv without argv[0].
    std::span<const std::string_view> args;
    bool stderr_is_terminal = false;
    /// CI, DO_NOT_TRACK or ULSP_NO_UPDATE_CHECK set to a non-empty value.
    bool environment_opted_out = false;
    UpdateState state;
    std::chrono::system_clock::time_point now;
};

/// Whether this invocation may make the once-a-day check.
bool notice_due(const NoticeInputs& inputs);

/// Reads the three environment opt-outs.
bool environment_opted_out();

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_NOTICE_HPP
