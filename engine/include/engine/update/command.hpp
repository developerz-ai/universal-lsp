// `ulsp update …` on the command line, and the update notice that may
// follow an interactive command. cli/main.cpp calls these and nothing else from
// the update module; `serve` never reaches them (ADR 0016).
#ifndef ULSP_ENGINE_UPDATE_COMMAND_HPP
#define ULSP_ENGINE_UPDATE_COMMAND_HPP

#include "engine/core/error.hpp"
#include "engine/update/release.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::update {

struct UpdateCommand {
    enum class Action : std::uint8_t { update, rollback, notice_on, notice_off, help };

    Action action = Action::update;
    Channel channel = Channel::stable;
    std::optional<Version> pinned;
    bool check_only = false;
    bool dry_run = false;
};

/// `args` starts after `update`. Bad usage is a `ConfigError` naming the flag.
core::Result<UpdateCommand> parse_update_command(std::span<const std::string_view> args);

std::string_view update_usage() noexcept;

/// The last line of a successful `ulsp update` ("" for none). `replaced`: the binary
/// changed; false: it is up to date. The caller's, since it knows more than this
/// module: which clients are set up (engine/install/command.hpp).
using LastLine = std::function<std::string(bool replaced)>;

/// Runs `ulsp update …` when `args` (argv without argv[0]) starts with that
/// verb, and refuses its old spelling `self-update` with exit 2; otherwise
/// returns nothing and the caller dispatches as before.
std::optional<int> run_update_command(std::span<const std::string_view> args,
                                      const LastLine& last_line = {});

/// After an interactive command: the once-a-day notice, if the user turned it
/// on and no opt-out applies. Never throws; a failed check prints one line.
void maybe_print_notice(std::span<const std::string_view> args) noexcept;

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_COMMAND_HPP
