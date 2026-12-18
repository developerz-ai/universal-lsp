#include "engine/update/command.hpp"

#include "engine/update/install_location.hpp"
#include "engine/update/notice.hpp"
#include "engine/update/replace.hpp"
#include "engine/update/self_update.hpp"
#include "engine/version.h"

#include <iostream>
#include <string>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace ulsp::update {
namespace {

// The verb's name until 2026-12-15. Refused, never run: one path, no alias.
constexpr std::string_view kRetiredVerb = "self-update";

core::ConfigError bad_usage(const std::string& problem) {
    return core::ConfigError("ulsp update", problem, "run `ulsp update --help`");
}

bool stderr_is_terminal() {
#if defined(_WIN32)
    return ::_isatty(2) != 0;
#else
    return ::isatty(STDERR_FILENO) != 0;
#endif
}

Version current_version() {
    return Version{ULSP_VERSION_MAJOR, ULSP_VERSION_MINOR, ULSP_VERSION_PATCH, {}};
}

int report(const core::Error& error) {
    std::cerr << "ulsp: " << error.what() << '\n';
    return error.code() == core::ErrorCode::config ? 2 : 1;
}

int set_notice(bool on) {
    core::Result<std::filesystem::path> dir = state_dir();
    if (!dir) {
        return report(dir.error());
    }
    core::Result<UpdateState> state = load_state(dir.value());
    if (!state) {
        return report(state.error());
    }
    state.value().notice = on;
    if (auto saved = save_state(dir.value(), state.value()); !saved) {
        return report(saved.error());
    }
    std::cout << "update notice " << (on ? "on" : "off") << " ("
              << (dir.value() / "update.json").string() << ")\n";
    return 0;
}

int run(const UpdateCommand& command, const std::filesystem::path& self,
        const InstallHooks& install) {
    const Manager manager = detect_manager(self);
    const bool changes_binary =
        command.action == UpdateCommand::Action::rollback || !command.check_only;
    if (manager != Manager::none && changes_binary && !command.dry_run) {
        std::cerr << "ulsp: " << self.string() << " is managed by " << to_string(manager)
                  << "; update it with: " << manager_update_command(manager) << '\n';
        return 2;
    }
    if (command.action == UpdateCommand::Action::rollback) {
        // The binary rolled back to may predate what an interrupted `ulsp install`
        // left journaled: settled first, its record reads the same to either.
        if (install.before_rollback) {
            const auto settled = install.before_rollback();
            if (!settled) {
                return report(settled.error());
            }
            std::cout << settled.value();
        }
        if (auto rolled = rollback_binary(self); !rolled) {
            return report(rolled.error());
        }
        std::cout << "rolled back " << self.string() << " (run again to undo)\n";
        return 0;
    }
    UpdateRequest request;
    request.channel = command.channel;
    request.pinned = command.pinned;
    request.check_only = command.check_only;
    request.dry_run = command.dry_run;
    request.target = self;
    request.current = current_version();
    request.key = release_key();
    request.release_target = std::string(release_target());
    core::Result<UpdateOutcome> outcome = self_update(request, std::cout);
    if (!outcome) {
        return report(outcome.error());
    }
    const UpdateOutcome& done = outcome.value();
    switch (done.kind) {
    case UpdateOutcome::Kind::up_to_date:
        std::cout << "ulsp " << done.from.to_string() << " is up to date\n";
        break;
    case UpdateOutcome::Kind::available:
        std::cout << "ulsp " << done.to.to_string() << " is available (installed "
                  << done.from.to_string() << "); update with: " << manager_update_command(manager)
                  << '\n';
        break;
    case UpdateOutcome::Kind::verified:
        std::cout << "dry run: " << done.to.to_string()
                  << " downloaded and verified; nothing replaced\n";
        break;
    case UpdateOutcome::Kind::updated:
        std::cout << "updated " << self.string() << " to " << done.to.to_string()
                  << "; a running daemon is replaced on the next connect\n"
                  << "undo with: ulsp update --rollback\n";
        break;
    }
    const bool updated = done.kind == UpdateOutcome::Kind::updated;
    if (install.last_line && (updated || done.kind == UpdateOutcome::Kind::up_to_date)) {
        std::cout << install.last_line(updated);
    }
    return 0;
}

} // namespace

core::Result<UpdateCommand> parse_update_command(std::span<const std::string_view> args) {
    UpdateCommand command;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--help" || arg == "-h") {
            command.action = UpdateCommand::Action::help;
        } else if (arg == "--check") {
            command.check_only = true;
        } else if (arg == "--dry-run") {
            command.dry_run = true;
        } else if (arg == "--rollback") {
            command.action = UpdateCommand::Action::rollback;
        } else if (arg == "--version" && has_value) {
            command.pinned = parse_version(args[++i]);
            if (!command.pinned) {
                return core::fail(bad_usage("--version '" + std::string(args[i]) +
                                            "' is not X.Y.Z or X.Y.Z-pre"));
            }
        } else if (arg == "--channel" && has_value) {
            const std::string_view value = args[++i];
            if (value != "stable" && value != "beta") {
                return core::fail(
                    bad_usage("--channel is stable or beta, not '" + std::string(value) + "'"));
            }
            command.channel = value == "beta" ? Channel::beta : Channel::stable;
        } else if (arg == "--notice" && has_value &&
                   (args[i + 1] == "on" || args[i + 1] == "off")) {
            command.action = args[++i] == "on" ? UpdateCommand::Action::notice_on
                                               : UpdateCommand::Action::notice_off;
        } else {
            return core::fail(bad_usage("unknown or incomplete option '" + std::string(arg) + "'"));
        }
    }
    if (command.action == UpdateCommand::Action::rollback &&
        (command.check_only || command.dry_run || command.pinned)) {
        return core::fail(bad_usage("--rollback takes no other option"));
    }
    if (command.pinned && command.channel == Channel::beta) {
        return core::fail(bad_usage("--version pins one release; --channel does not apply"));
    }
    return command;
}

std::string_view update_usage() noexcept {
    return "usage: ulsp update [--check] [--dry-run] [--channel stable|beta] "
           "[--version X.Y.Z]\n"
           "       ulsp update --rollback\n"
           "       ulsp update --notice on|off\n"
           "\n"
           "Downloads the release for this platform from GitHub, verifies its minisign\n"
           "signature and sha256, and atomically replaces this binary, keeping the previous\n"
           "one for --rollback. Nothing else in ulsp touches the network.\n"
           "\n"
           "  --check          report whether a newer release exists; change nothing\n"
           "  --dry-run        download and verify; replace nothing\n"
           "  --channel beta   include prereleases\n"
           "  --version X.Y.Z  install exactly that release (downgrades allowed)\n"
           "  --rollback       swap back to the binary the last update replaced\n"
           "  --notice on|off  a once-a-day 'newer version' line after interactive\n"
           "                   commands (default off; never in CI, DO_NOT_TRACK,\n"
           "                   ULSP_NO_UPDATE_CHECK, or `serve`)\n";
}

std::optional<int> run_update_command(std::span<const std::string_view> args,
                                      const InstallHooks& install) {
    // Only the first argument names the verb: `ulsp plugin update` is the plugin command's.
    if (!args.empty() && args.front() == kRetiredVerb) {
        std::cerr << "ulsp: `" << kRetiredVerb << "` is now `ulsp update`\n";
        return 2;
    }
    if (args.empty() || args.front() != "update") {
        return std::nullopt;
    }
    core::Result<UpdateCommand> parsed = parse_update_command(args.subspan(1));
    if (!parsed) {
        std::cerr << parsed.error().what() << "\n\n" << update_usage();
        return 2;
    }
    const UpdateCommand& command = parsed.value();
    try {
        switch (command.action) {
        case UpdateCommand::Action::help:
            std::cout << update_usage();
            return 0;
        case UpdateCommand::Action::notice_on:
            return set_notice(true);
        case UpdateCommand::Action::notice_off:
            return set_notice(false);
        case UpdateCommand::Action::update:
        case UpdateCommand::Action::rollback:
            break;
        }
        core::Result<std::filesystem::path> self = current_executable();
        if (!self) {
            return report(self.error());
        }
        return run(command, self.value(), install);
    } catch (const core::Error& e) {
        return report(e);
    }
}

void maybe_print_notice(std::span<const std::string_view> args) noexcept {
    try {
        core::Result<std::filesystem::path> dir = state_dir();
        if (!dir) {
            return;
        }
        core::Result<UpdateState> state = load_state(dir.value());
        if (!state) {
            return;
        }
        const NoticeInputs inputs{args, stderr_is_terminal(), environment_opted_out(),
                                  state.value(), std::chrono::system_clock::now()};
        if (!notice_due(inputs)) {
            return;
        }
        // Recorded before the request: an offline box checks once a day, not per command.
        state.value().last_check = inputs.now;
        if (!save_state(dir.value(), state.value())) {
            return;
        }
        HttpOptions http;
        http.timeout = std::chrono::milliseconds{2000};
        http.max_body = std::size_t{4} << 20U;
        core::Result<Release> latest =
            latest_release(std::string(kReleasesApi), Channel::stable, http);
        if (!latest) {
            std::cerr << "ulsp: update check failed: " << latest.error().problem()
                      << " (turn the notice off: ulsp update --notice off)\n";
            return;
        }
        if (latest.value().version > current_version()) {
            core::Result<std::filesystem::path> self = current_executable();
            const Manager manager = self ? detect_manager(self.value()) : Manager::none;
            std::cerr << "ulsp: " << latest.value().tag << " is available (installed "
                      << ULSP_VERSION_STRING
                      << "); update with: " << manager_update_command(manager) << '\n';
        }
    } catch (...) { // advisory output must never fail the command it follows
        std::cerr << "ulsp: update check failed unexpectedly\n";
    }
}

} // namespace ulsp::update
