#include "engine/update/notice.hpp"

#include "engine/update/auto_policy.hpp"

#include <algorithm>
#include <array>

namespace ulsp::update {

namespace {

/// The interactive commands a notice may follow. `serve` is absent by design:
/// a serving process never touches the network (ADR 0016).
constexpr std::array<std::string_view, 7> kInteractive{"--version", "-V",      "--help",   "-h",
                                                       "help",      "install", "uninstall"};

} // namespace

bool notice_due(const NoticeInputs& inputs) {
    return inputs.state.notice && !inputs.updates_itself && inputs.stderr_is_terminal &&
           !inputs.environment_opted_out && !inputs.args.empty() &&
           std::ranges::find(kInteractive, inputs.args.front()) != kInteractive.end() &&
           check_due(inputs.state.last_check, inputs.now);
}

} // namespace ulsp::update
