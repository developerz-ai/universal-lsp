// The opt-in "a newer ulsp exists" notice (ADR 0016), for an install that something else
// updates: off by default, never from `serve`, never in CI or under DO_NOT_TRACK /
// ULSP_NO_UPDATE_CHECK, only to a terminal, at most once a day, and never from a ulsp that
// updates itself (ADR 0033), which has no news for anybody. The policy is one pure function
// so every rule is a unit test; the clock is injected.
#ifndef ULSP_ENGINE_UPDATE_NOTICE_HPP
#define ULSP_ENGINE_UPDATE_NOTICE_HPP

#include "engine/update/state.hpp"

#include <span>
#include <string_view>

namespace ulsp::update {

struct NoticeInputs {
    /// argv without argv[0].
    std::span<const std::string_view> args;
    bool stderr_is_terminal = false;
    /// CI, DO_NOT_TRACK or ULSP_NO_UPDATE_CHECK set to a non-empty value.
    bool environment_opted_out = false;
    /// Automatic updates are on for this install.
    bool updates_itself = false;
    UpdateState state;
    WallTime now;
};

/// Whether this invocation may make the once-a-day check.
bool notice_due(const NoticeInputs& inputs);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_NOTICE_HPP
