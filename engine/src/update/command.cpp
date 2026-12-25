#include "engine/update/command.hpp"

#include "engine/core/stdio.hpp"
#include "engine/update/auto_update.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/notice.hpp"
#include "engine/update/replace.hpp"
#include "engine/update/self_update.hpp"
#include "update/start_check.hpp"

#include <chrono>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::update {
namespace {

void set(cli::Output& out, std::string_view key, const std::string& value) {
    out.doc.set(out.data, key, out.doc.string(value));
}

/// `data.manager`: one word, where `to_string` is for a sentence.
std::string manager_id(Manager manager) {
    switch (manager) {
    case Manager::none:
        return "none";
    case Manager::npm:
        return "npm";
    case Manager::homebrew:
        return "homebrew";
    case Manager::scoop:
        return "scoop";
    case Manager::winget:
        return "winget";
    case Manager::system_package:
        return "system";
    }
    return "none";
}

cli::Answer set_notice(const Installed& here, bool on, cli::Output& out) {
    const std::filesystem::path dir = here.state ? *here.state : state_dir().value();
    static_cast<void>(change_state(dir, [on](UpdateState& state) { state.notice = on; }).value());
    const std::string file = state_file(dir).string();
    set(out, "outcome", on ? "notice_on" : "notice_off");
    set(out, "path", file);
    cli::Answer answer;
    answer.summary = std::string("update notice ") + (on ? "on" : "off") + " (" + file + ")";
    if (on && hold_now(here) == Hold::none) {
        answer.summary += "; this ulsp updates itself, so there is none while it does";
    }
    return answer;
}

/// A choice of the person's in the state, taken back when what they asked for fails.
/// Written before it is done: killed in between, no automatic update undoes a choice.
class Choice {
public:
    /// Without a state directory there is no automatic update to tell.
    Choice(const Installed& here, const std::function<void(UpdateState&)>& choose) {
        if (!here.state) {
            return;
        }
        auto changed = change_state(*here.state, [&](UpdateState& state) {
            before_ = state;
            choose(state);
        });
        if (changed) {
            dir_ = here.state;
        } else {
            problem_ = changed.error().problem() + " (" + changed.error().fix() + ")";
        }
    }

    ~Choice() {
        if (dir_ && !kept_) {
            static_cast<void>(change_state(*dir_, [this](UpdateState& state) {
                state.pinned = before_.pinned;
                state.skipped = before_.skipped;
            }));
        }
    }

    Choice(const Choice&) = delete;
    Choice& operator=(const Choice&) = delete;
    Choice(Choice&&) = delete;
    Choice& operator=(Choice&&) = delete;

    /// It was done. `noted`, or that it could not be noted: a line of the answer.
    std::string keep(std::string_view noted) {
        kept_ = true;
        if (!problem_.empty()) {
            return "automatic updates do not know of it: " + problem_ + "\n";
        }
        return dir_ && !noted.empty() ? std::string(noted) + "\n" : "";
    }

private:
    std::optional<std::filesystem::path> dir_;
    UpdateState before_;
    std::string problem_;
    bool kept_ = false;
};

/// The lock whoever replaces the binary holds. Where there can be none (no home directory,
/// one that is read-only) no automatic update runs either, which needs it too.
std::optional<core::FileLock> alone(const Installed& here) {
    std::optional<core::FileLock> lock;
    if (!here.state) {
        return lock;
    }
    try {
        lock = lock_updates(*here.state);
    } catch (const core::IoError&) {
        return lock;
    }
    if (!lock) {
        throw core::IoError("update::run_update", "another ulsp is updating right now",
                            "run this again when it is done");
    }
    return lock;
}

cli::Answer roll_back(const Installed& here, cli::Output& out, const UpdateHooks& hooks) {
    const std::filesystem::path& self = here.request.target;
    cli::Answer answer;
    // The binary rolled back to may predate what an interrupted `ulsp install`
    // left journaled: settled first, its record reads the same to either.
    if (hooks.before_rollback) {
        answer.text = hooks.before_rollback().value();
    }
    std::string noted;
    Choice skip(here, [&](UpdateState& state) {
        if (state.skipped && *state.skipped > here.request.current) {
            state.skipped.reset(); // this undoes the rollback from that one
        } else {
            state.skipped = here.request.current;
            noted = "automatic updates skip " + here.request.current.to_string() +
                    " and wait for a newer one";
        }
    });
    const bool automatic = hold_now(here) == Hold::none;
    const Accept ready = [&](const std::filesystem::path& previous) {
        return starts(previous, here.request.start_limit);
    };
    static_cast<void>(rollback_binary(self, ready).value());
    set(out, "outcome", "rolled_back");
    set(out, "path", self.string());
    answer.summary = "rolled back " + self.string() + " (run again to undo)";
    answer.text += answer.summary + "\n" + skip.keep(automatic ? noted : "");
    return answer;
}

cli::VerbFailure managed(const std::filesystem::path& self, Manager manager, std::string fix) {
    return {cli::Exit::usage, self.string() + " is managed by " + std::string(to_string(manager)),
            std::move(fix)};
}

/// The `outcome` word, and the line that says it.
std::string_view describe(const UpdateOutcome& done, const std::filesystem::path& self,
                          Manager manager, cli::Answer& answer) {
    const std::string from = done.from.to_string();
    const std::string to = done.to.to_string();
    switch (done.kind) {
    case UpdateOutcome::Kind::up_to_date:
        answer.summary = "ulsp " + from + " is up to date";
        return "up_to_date";
    case UpdateOutcome::Kind::available:
        if (auto command = manager_update_command(manager); !command.empty()) {
            answer.next.push_back(std::move(command));
        }
        answer.summary = "ulsp " + to + " is available (installed " + from +
                         "); update with: " + manager_update_advice(manager, done.to);
        return "available";
    case UpdateOutcome::Kind::verified:
        answer.summary = "dry run: " + to + " downloaded and verified; nothing replaced";
        return "verified";
    case UpdateOutcome::Kind::updated:
        answer.next.emplace_back("ulsp update --rollback");
        answer.summary = "updated " + self.string() + " to " + to +
                         "; a running daemon is replaced on the next connect";
        answer.text = answer.summary + "\nundo with: " + answer.next.back() +
                      "\nor, should the new one not start: " + put_back_by_hand(self) + "\n";
        return "updated";
    }
    throw core::InvariantError("update::describe", "an outcome outside the enum",
                               "self_update returns every UpdateOutcome");
}

} // namespace

cli::Answer update_answer(const UpdateOutcome& done, const std::filesystem::path& self,
                          Manager manager, cli::Output& out) {
    cli::Answer answer;
    set(out, "path", self.string());
    set(out, "manager", manager_id(manager));
    set(out, "outcome", std::string(describe(done, self, manager, answer)));
    set(out, "installed", done.from.to_string());
    set(out, "release", done.to.to_string());
    return answer;
}

UpdateCommand update_command(const cli::Parsed& parsed) {
    UpdateCommand command;
    command.check_only = parsed.has("--check");
    command.dry_run = parsed.has("--dry-run");
    command.channel = parsed.text("--channel") == "beta" ? Channel::beta : Channel::stable;
    if (const auto version = parsed.value("--version")) {
        command.pinned = parse_version(*version);
        if (!command.pinned) {
            throw cli::UsageError("--version is '" + *version + "'", "write X.Y.Z or X.Y.Z-pre",
                                  parsed.command);
        }
    }
    const std::size_t given = parsed.flags.size() - (parsed.has("--json") ? 1U : 0U);
    for (const std::string_view only : {"--rollback", "--notice", "--auto"}) {
        if (parsed.has(only) && given > 1) {
            throw cli::UsageError(std::string(only) + " takes no other option", "give it alone",
                                  parsed.command);
        }
    }
    using Action = UpdateCommand::Action;
    if (parsed.has("--rollback")) {
        command.action = Action::rollback;
    } else if (const auto notice = parsed.value("--notice")) {
        command.action = *notice == "on" ? Action::notice_on : Action::notice_off;
    } else if (const auto automatic = parsed.value("--auto")) {
        command.action = *automatic == "on"    ? Action::auto_on
                         : *automatic == "off" ? Action::auto_off
                                               : Action::auto_run;
    }
    if (command.pinned && parsed.has("--channel")) {
        throw cli::UsageError("--version pins one release", "drop --channel", parsed.command);
    }
    return command;
}

cli::Answer update_binary(const UpdateCommand& command, UpdateRequest request, Manager manager,
                          cli::Output& out, const LastLine& last_line) {
    const bool refused = manager != Manager::none && !command.check_only && !command.dry_run;
    if (refused && !updates_from_a_file(manager)) {
        throw managed(request.target, manager,
                      "update it with: " + manager_update_advice(manager, request.current));
    }
    request.channel = command.channel;
    request.pinned = command.pinned;
    request.check_only = command.check_only || refused;
    request.dry_run = command.dry_run;
    const UpdateOutcome done = self_update(request, out.progress).value();
    if (refused && done.kind == UpdateOutcome::Kind::available) {
        throw managed(request.target, manager,
                      "update it with: " + manager_update_advice(manager, done.to));
    }
    cli::Answer answer = update_answer(done, request.target, manager, out);
    const bool updated = done.kind == UpdateOutcome::Kind::updated;
    if (answer.text.empty()) {
        answer.text = answer.summary + "\n";
    }
    if (last_line && (updated || done.kind == UpdateOutcome::Kind::up_to_date)) {
        answer.text += last_line(updated);
    }
    return answer;
}

namespace {

/// `ulsp update`, with or without `--version`.
cli::Answer install_chosen(const UpdateCommand& command, const Installed& here, cli::Output& out,
                           const LastLine& last_line) {
    const auto update = [&] {
        return update_binary(command, here.request, here.manager, out, last_line);
    };
    if (here.manager != Manager::none || command.check_only || command.dry_run) {
        return update(); // it replaces nothing
    }
    const std::optional<core::FileLock> lock = alone(here);
    Choice choice(here, [&](UpdateState& state) {
        state.pinned = command.pinned; // without --version: none any more
        if (!command.pinned) {
            state.skipped.reset();
        }
    });
    const bool held = hold_now(here) == Hold::pinned; // and by nothing else
    cli::Answer answer = update();
    answer.text += choice.keep(held ? "automatic updates stay off until `ulsp update` without "
                                      "--version, or `ulsp update --auto on`"
                                    : "");
    return answer;
}

} // namespace

cli::Answer run_update(const cli::Parsed& parsed, cli::Output& out, const UpdateHooks& hooks,
                       const Installed& here) {
    using Action = UpdateCommand::Action;
    const UpdateCommand command = update_command(parsed);
    switch (command.action) {
    case Action::notice_on:
    case Action::notice_off:
        return set_notice(here, command.action == Action::notice_on, out);
    case Action::auto_on:
    case Action::auto_off:
        return set_automatic(here, command.action == Action::auto_on, out);
    case Action::auto_run:
        return run_automatic(here, std::chrono::system_clock::now(), out, hooks.daemon_log);
    case Action::rollback: {
        if (here.manager != Manager::none) {
            throw managed(here.request.target, here.manager,
                          "install the older version with it; the files of every release: " +
                              std::string(kReleasesPage));
        }
        const std::optional<core::FileLock> lock = alone(here);
        return roll_back(here, out, hooks);
    }
    case Action::update:
        break;
    }
    return install_chosen(command, here, out, hooks.last_line);
}

void maybe_print_notice(std::span<const std::string_view> args) noexcept {
    try {
        const core::Result<std::filesystem::path> dir = state_dir();
        const core::Result<UpdateState> state =
            dir ? load_state(dir.value()) : core::Result<UpdateState>(core::fail(dir.error()));
        if (!state || !state.value().notice) {
            return;
        }
        const Installed here = this_ulsp();
        const std::string opted_out_by = opt_out_variable();
        NoticeInputs inputs{args,
                            core::stderr_is_terminal(),
                            !opted_out_by.empty(),
                            hold_now(here) == Hold::none,
                            {},
                            std::chrono::system_clock::now()};
        bool due = false;
        // Recorded before the request: an offline box checks once a day, not per command.
        const auto recorded = change_state(dir.value(), [&](UpdateState& now) {
            inputs.state = now;
            due = notice_due(inputs);
            if (due) {
                now.last_check = inputs.now;
            }
        });
        if (!recorded || !due) {
            return;
        }
        HttpOptions http;
        http.timeout = std::chrono::milliseconds{2000};
        http.max_body = std::size_t{4} << 20U;
        const auto releases = recent_releases(std::string(kReleasesApi), http);
        const auto latest = releases
                                ? select_release(releases.value(), Channel::stable, std::nullopt)
                                : core::Result<Release>(core::fail(releases.error()));
        if (!latest) {
            std::cerr << "ulsp: update check failed: " << latest.error().problem()
                      << " (turn the notice off: ulsp update --notice off)\n";
            return;
        }
        if (latest.value().version > here.request.current) {
            std::cerr << "ulsp: " << latest.value().tag << " is available (installed "
                      << here.request.current.to_string() << "); update with: "
                      << manager_update_advice(here.manager, latest.value().version) << '\n';
        }
    } catch (...) { // advisory output must never fail the command it follows
        std::cerr << "ulsp: update check failed unexpectedly\n";
    }
}

} // namespace ulsp::update
