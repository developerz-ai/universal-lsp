// ulsp keeping itself up to date (ADR 0033). A session asks `automatic_update_due`, which
// touches no network, and starts `ulsp update --auto run` as a process of its own;
// `run_automatic` there looks for a release, installs what the rules (auto_policy.hpp) allow
// the way `ulsp update` does, and writes down how it went for `ulsp doctor`.
#ifndef ULSP_ENGINE_UPDATE_AUTO_UPDATE_HPP
#define ULSP_ENGINE_UPDATE_AUTO_UPDATE_HPP

#include "engine/cli/answer.hpp"
#include "engine/cli/cli.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/core/log.hpp"
#include "engine/update/auto_policy.hpp"
#include "engine/update/self_update.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::update {

/// One installed ulsp: what the rules ask about it, and where its releases come from. A
/// test has one of its own, with a key and a server of its own.
struct Installed {
    /// The binary, its version, its target, the key its releases are signed with.
    UpdateRequest request;
    Manager manager = Manager::none;
    bool release_build = false;
    bool container = false;
    /// Where `update.json` is; nothing without a home directory.
    std::optional<std::filesystem::path> state;
};

/// The one that runs.
Installed this_ulsp();

/// Held by whoever replaces the binary, a person's `ulsp update` too.
/// Nothing while another ulsp has it.
std::optional<core::FileLock> lock_updates(const std::filesystem::path& state);

/// The variable set that says never to look for a release: CI, DO_NOT_TRACK or
/// ULSP_NO_UPDATE_CHECK; "" when none is.
std::string opt_out_variable();

/// Whether a session is to start `ulsp update --auto run` now. Probes the target once without
/// waiting or using the network. A still-busy target leaves any pending retry unspent.
bool automatic_update_due(const Installed& here, WallTime now);

/// Why `here` does not update itself, `Hold::none` when eligible (including a busy target),
/// or nothing if state or target access cannot be determined.
std::optional<Hold> hold_now(const Installed& here);

/// One line in the daemon's log.
using DaemonLog = std::function<void(core::LogLevel, std::string_view)>;

/// `ulsp update --auto run`. Serializes updaters and asks GitHub at most once in
/// `check_interval`, except to retry confirmed sharing contention. Waits for that contention
/// here, not in the session. Reports the result in state, in `log` and in the answer.
cli::Answer run_automatic(const Installed& here, WallTime now, cli::Output& out,
                          const DaemonLog& log);

/// `ulsp update --auto on|off`.
cli::Answer set_automatic(const Installed& here, bool on, cli::Output& out);

/// For `ulsp doctor` and `ulsp daemon status`.
cli::UpdateStanding update_standing(const Installed& here);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_AUTO_UPDATE_HPP
