// `ulsp update …` on the command line, and the update notice that may
// follow an interactive command. cli/main.cpp calls these and, for a session, what
// auto_update.hpp answers without the network; `serve` never reaches these (ADR 0016).
#ifndef ULSP_ENGINE_UPDATE_COMMAND_HPP
#define ULSP_ENGINE_UPDATE_COMMAND_HPP

#include "engine/cli/answer.hpp"
#include "engine/core/error.hpp"
#include "engine/update/auto_update.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/release.hpp"
#include "engine/update/self_update.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::update {

struct UpdateCommand {
    enum class Action : std::uint8_t {
        update,
        rollback,
        notice_on,
        notice_off,
        auto_on,
        auto_off,
        auto_run
    };

    Action action = Action::update;
    Channel channel = Channel::stable;
    std::optional<Version> pinned;
    bool check_only = false;
    bool dry_run = false;
};

/// What `parsed` (a row of the command table) asks for. Throws UsageError for
/// options that exclude each other and for a version that is none.
UpdateCommand update_command(const cli::Parsed& parsed);

/// The last line of a successful `ulsp update` ("" for none). `replaced`: the binary
/// changed; false: it is up to date. The caller's, since it knows more than this
/// module: which clients are set up (engine/install/command.hpp).
using LastLine = std::function<std::string(bool replaced)>;

/// Run before `--rollback` swaps the binary: brings what this version wrote to a
/// state the older one reads (engine/install/command.hpp). Returns its report; an
/// error stops the rollback.
using BeforeRollback = std::function<core::Result<std::string>()>;

/// What `ulsp update` asks of the libraries that depend on this one.
struct UpdateHooks {
    LastLine last_line;
    BeforeRollback before_rollback;
    /// Where `--auto run`, which nobody watches, says how it went.
    DaemonLog daemon_log;
};

/// What `self_update` did, said and as `data`.
cli::Answer update_answer(const UpdateOutcome& done, const std::filesystem::path& self,
                          Manager manager, cli::Output& out);

/// Updates `request.target` as `command` says, or refuses what `manager` owns with the command
/// that updates it. The caller fills in where to look and what is installed.
cli::Answer update_binary(const UpdateCommand& command, UpdateRequest request, Manager manager,
                          cli::Output& out, const LastLine& last_line = {});

/// Runs `ulsp update …` for `here`, and keeps what the person chose with it: after
/// `--version` no automatic update comes over that version, after `--rollback` none brings
/// back the one rolled back from.
cli::Answer run_update(const cli::Parsed& parsed, cli::Output& out, const UpdateHooks& hooks = {},
                       const Installed& here = this_ulsp());

/// After an interactive command: the once-a-day notice, if the user turned it
/// on and no opt-out applies. Never throws; a failed check prints one line.
void maybe_print_notice(std::span<const std::string_view> args) noexcept;

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_COMMAND_HPP
