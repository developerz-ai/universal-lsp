#include "engine/update/command.hpp"

#include "engine/core/stdio.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/notice.hpp"
#include "engine/update/replace.hpp"
#include "engine/update/self_update.hpp"
#include "engine/version.h"

#include <iostream>
#include <string>

namespace ulsp::update {
namespace {

Version current_version() {
    return Version{ULSP_VERSION_MAJOR, ULSP_VERSION_MINOR, ULSP_VERSION_PATCH, {}};
}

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

cli::Answer set_notice(bool on, cli::Output& out) {
    const std::filesystem::path dir = state_dir().value();
    UpdateState state = load_state(dir).value();
    state.notice = on;
    static_cast<void>(save_state(dir, state).value());
    const std::string file = (dir / "update.json").string();
    set(out, "outcome", on ? "notice_on" : "notice_off");
    set(out, "path", file);
    cli::Answer answer;
    answer.summary = std::string("update notice ") + (on ? "on" : "off") + " (" + file + ")";
    return answer;
}

cli::Answer roll_back(const std::filesystem::path& self, cli::Output& out,
                      const InstallHooks& install) {
    cli::Answer answer;
    // The binary rolled back to may predate what an interrupted `ulsp install`
    // left journaled: settled first, its record reads the same to either.
    if (install.before_rollback) {
        answer.text = install.before_rollback().value();
    }
    static_cast<void>(rollback_binary(self).value());
    set(out, "outcome", "rolled_back");
    set(out, "path", self.string());
    answer.summary = "rolled back " + self.string() + " (run again to undo)";
    answer.text += answer.summary + "\n";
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
    for (const std::string_view alone : {"--rollback", "--notice"}) {
        if (parsed.has(alone) && given > 1) {
            throw cli::UsageError(std::string(alone) + " takes no other option", "give it alone",
                                  parsed.command);
        }
    }
    if (parsed.has("--rollback")) {
        command.action = UpdateCommand::Action::rollback;
    } else if (const auto notice = parsed.value("--notice")) {
        command.action =
            *notice == "on" ? UpdateCommand::Action::notice_on : UpdateCommand::Action::notice_off;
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

cli::Answer run_update(const cli::Parsed& parsed, cli::Output& out, const InstallHooks& install) {
    const UpdateCommand command = update_command(parsed);
    if (command.action == UpdateCommand::Action::notice_on ||
        command.action == UpdateCommand::Action::notice_off) {
        return set_notice(command.action == UpdateCommand::Action::notice_on, out);
    }
    const std::filesystem::path self = current_executable().value();
    const Manager manager = detect_manager(self);
    if (command.action == UpdateCommand::Action::rollback) {
        if (manager != Manager::none) {
            throw managed(self, manager,
                          "install the older version with it; the files of every release: " +
                              std::string(kReleasesPage));
        }
        return roll_back(self, out, install);
    }
    UpdateRequest request;
    request.target = self;
    request.current = current_version();
    request.key = release_key();
    request.release_target = std::string(release_target());
    return update_binary(command, std::move(request), manager, out, install.last_line);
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
        const NoticeInputs inputs{args, core::stderr_is_terminal(), environment_opted_out(),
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
                      << ULSP_VERSION_STRING << "); update with: "
                      << manager_update_advice(manager, latest.value().version) << '\n';
        }
    } catch (...) { // advisory output must never fail the command it follows
        std::cerr << "ulsp: update check failed unexpectedly\n";
    }
}

} // namespace ulsp::update
