#include "engine/update/auto_update.hpp"

#include "engine/core/one_line.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/core/utf8.hpp"
#include "engine/crash/build.hpp"
#include "engine/version.h"

#include <cstdlib>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ulsp::update {
namespace fs = std::filesystem;

namespace {

constexpr std::chrono::minutes kPatience{30};
constexpr std::string_view kBusy = "installed binary is busy";

Situation situation(const Installed& here, UpdateState state, WallTime now) {
    return {.current = here.request.current,
            .release_build = here.release_build,
            .container = here.container,
            .manager = here.manager,
            .in_version_directory = !version_directory(here.request.target).empty(),
            .writable = true, // Policy first; the target is probed separately.
            .opted_out_by = opt_out_variable(),
            .state = std::move(state),
            .now = now,
            .releases = {}};
}

std::string reason(const Situation& s, const fs::path& binary, Hold hold) {
    switch (hold) {
    case Hold::development_build:
        return "a development build is no release";
    case Hold::container:
        return "it is part of a container, updated with its image";
    case Hold::manager:
        return std::string(to_string(s.manager)) + " manages " + binary.string();
    case Hold::version_directory:
        return version_directory(binary).string() + " is the directory of one version";
    case Hold::read_only:
        return "this user may not replace " + binary.string();
    case Hold::environment:
        return s.opted_out_by + " is set";
    case Hold::turned_off:
        return "turned off with `ulsp update --auto off`";
    case Hold::pinned:
        return "off since `ulsp update --version " + s.state.pinned.value().to_string() + "`";
    case Hold::none:
        return {};
    }
    return "";
}

std::string brief(const std::string& text) {
    constexpr std::size_t enough = 400;
    return std::string(core::utf8::head(core::utf8::repaired(core::one_line(text)), enough));
}

struct Outcome {
    std::string_view word; // `outcome` of `--json`
    std::string line;
    std::optional<Version> next_major;
    std::optional<UpdateState::Update> update;
    bool retry_busy = false;
};

Outcome busy() {
    return {"busy", std::string(kBusy), {}, {}, true};
}

Outcome held(std::string why) {
    return {"held", "no automatic update: " + std::move(why), {}, {}};
}

Outcome failed(std::string why) {
    return {"failed", "failed: " + std::move(why), {}, {}};
}

core::IoError probe_error(const fs::path& file, const ReplaceProbe& probe) {
    return {"update::replaceable", "cannot probe " + file.string() + ": " + probe.error.message(),
            "check that the installed binary and its directory are accessible"};
}

std::optional<Outcome> probe_refusal(const fs::path& file, const ReplaceProbe& probe) {
    switch (probe.access) {
    case ReplaceAccess::allowed:
        return std::nullopt;
    case ReplaceAccess::denied:
        return held("this user may not replace " + file.string());
    case ReplaceAccess::failed:
        return failed(probe_error(file, probe).problem());
    case ReplaceAccess::busy:
        return busy();
    }
    return std::nullopt;
}

core::Result<fs::file_time_type> written_at(const fs::path& file) {
    std::error_code error;
    const auto time = fs::last_write_time(file, error);
    if (error) {
        return core::fail(core::IoError("update::written_at",
                                        "cannot read installed binary timestamp: " + file.string() +
                                            ": " + error.message(),
                                        "check that the installed binary is accessible"));
    }
    return time;
}

std::optional<Outcome> unchanged(const fs::path& file, fs::file_time_type before) {
    const auto after = written_at(file);
    if (!after) {
        return failed(after.error().problem());
    }
    if (after.value() != before) {
        return held("installed binary timestamp changed");
    }
    return std::nullopt;
}

Outcome look_and_install(const Installed& here, const fs::path& dir, WallTime now,
                         fs::file_time_type installed_at, std::ostream& progress,
                         const std::function<void()>& on_wait) {
    UpdateRequest request = here.request;
    const fs::path& file = request.target;
    request.http.until = std::chrono::steady_clock::now() + kPatience;
    core::Result<std::vector<Release>> releases = recent_releases(request.api, request.http);
    if (!releases) {
        return failed(releases.error().problem());
    }
    core::Result<UpdateState> state = load_state(dir);
    if (!state) {
        return failed(state.error().problem());
    }
    Situation s = situation(here, std::move(state).value(), now);
    s.releases = std::move(releases).value();
    const Decision decision = decide(s);
    if (decision.hold != Hold::none) {
        return held(reason(s, file, decision.hold));
    }
    Outcome out{"up_to_date", "nothing newer to install", decision.next_major, {}};
    if (!decision.install) {
        return out;
    }
    const auto recheck = [&]() -> std::optional<Outcome> {
        const core::Result<UpdateState> latest = load_state(dir);
        if (!latest) {
            return failed(latest.error().problem());
        }
        const Situation current = situation(here, latest.value(), now);
        if (const Hold hold = decide(current).hold; hold != Hold::none) {
            return held(reason(current, file, hold));
        }
        return unchanged(file, installed_at);
    };
    std::optional<Outcome> refusal;
    request.still_wanted = [&] {
        if ((refusal = recheck())) {
            return false;
        }
        bool waited = false;
        const auto probe = replaceable(file, ProbeWait::bounded, [&] {
            waited = true;
            on_wait();
        });
        if (waited && (refusal = recheck())) {
            return false;
        }
        refusal = probe_refusal(file, probe);
        return !refusal;
    };
    std::error_code target_move_error;
    if (auto done = install_release(request, *decision.install, progress, &target_move_error);
        !done) {
        if (refusal && done.error().code() == core::ErrorCode::cancelled) {
            return *std::move(refusal);
        }
#if defined(_WIN32)
        if (target_move_error == std::error_code(ERROR_SHARING_VIOLATION, std::system_category())) {
            return busy();
        }
#endif
        return failed(done.error().problem());
    }
    const Version& to = decision.install->version;
    out.word = "updated";
    out.line = "updated " + request.current.to_string() + " to " + to.to_string();
    out.update = UpdateState::Update{request.current, to, now};
    return out;
}

cli::Answer said(cli::Output& out, std::string_view outcome, std::string summary) {
    out.doc.set(out.data, "outcome", out.doc.string(outcome));
    cli::Answer answer;
    answer.summary = std::move(summary);
    return answer;
}

fs::path state_of(const Installed& here) {
    return here.state ? *here.state : state_dir().value();
}

cli::Answer run_in(const fs::path& dir, const Installed& here, WallTime now, cli::Output& out,
                   const DaemonLog& log) {
    const std::optional<core::FileLock> alone = lock_updates(dir);
    if (!alone) {
        return said(out, "busy", "another ulsp is updating now");
    }
    const fs::path& file = here.request.target;
    const auto ineligible = [&](const Situation& s) -> std::optional<Outcome> {
        const Decision decision = decide(s);
        if (decision.hold != Hold::none) {
            return held(reason(s, file, decision.hold));
        }
        if (!decision.check) {
            return Outcome{"not_due",
                           "no automatic update: the last check was at " +
                               utc_text(s.state.last_check.value_or(now)) +
                               ", and there is one a day",
                           {},
                           {}};
        }
        return std::nullopt;
    };
    if (const auto stop = ineligible(situation(here, load_state(dir).value(), now))) {
        return said(out, stop->word, stop->line);
    }
    const auto started = std::chrono::steady_clock::now();
    bool wait_logged = false;
    const auto on_wait = [&] {
        if (!wait_logged) {
            wait_logged = true;
            log(core::LogLevel::info, "automatic update: waiting for the installed binary");
        }
    };
    const auto installed_at = written_at(file);
    const auto probe =
        installed_at ? replaceable(file, ProbeWait::bounded, on_wait) : ReplaceProbe{};
    std::optional<Outcome> stopped;
    bool quiet = false;
    // After waiting, reload policy and check the target under the state lock before stamping.
    const auto stamp = [&](UpdateState& state) {
        if ((stopped = ineligible(situation(here, state, now)))) {
            quiet = stopped->word == "not_due" || !wait_logged;
            return;
        }
        if (!installed_at) {
            stopped = failed(installed_at.error().problem());
        } else if (!(stopped = unchanged(file, installed_at.value()))) {
            stopped = probe_refusal(file, probe);
            quiet = probe.access == ReplaceAccess::denied && !wait_logged;
        }
        if (!stopped) {
            const auto elapsed = std::chrono::steady_clock::now() - started;
            state.last_check =
                wait_logged ? now + std::chrono::duration_cast<WallTime::duration>(elapsed) : now;
            state.last_result = "started, and did not finish";
            state.retry_busy = false;
        }
    };
    static_cast<void>(change_state(dir, stamp).value());
    if (quiet) {
        return said(out, stopped->word, stopped->line);
    }
    const Outcome done =
        stopped ? *std::move(stopped)
                : look_and_install(here, dir, now, installed_at.value(), out.progress, on_wait);
    const std::string result = brief(done.line);
    log(done.word == "failed" ? core::LogLevel::warn : core::LogLevel::info,
        "automatic update: " + result);
    const auto saved = change_state(dir, [&](UpdateState& state) {
        state.last_result = result;
        if (done.retry_busy) {
            state.retry_busy = true;
        }
        if (done.update || done.word == "up_to_date") {
            state.next_major = done.next_major;
        }
        if (done.update) {
            state.last_update = done.update;
            state.skipped.reset(); // there is something newer now
        }
    });
    if (!saved && done.line != "failed: " + saved.error().problem()) {
        log(core::LogLevel::warn,
            "automatic update: cannot record result: " + brief(saved.error().problem()));
    }
    cli::Answer answer = said(out, done.word, "automatic update: " + done.line);
    answer.exit = done.word == "failed" || !saved ? cli::Exit::internal : cli::Exit::ok;
    return answer;
}

Version built_version() {
    if (std::optional<Version> version = parse_version(ULSP_VERSION_STRING)) {
        return *std::move(version);
    }
    throw core::InvariantError("update::this_ulsp",
                               "ULSP_VERSION_STRING is no version: " ULSP_VERSION_STRING,
                               "write it as X.Y.Z in engine/version.h");
}

} // namespace

Installed this_ulsp() {
    Installed here;
    here.request.target = current_executable().value();
    here.request.current = built_version();
    here.request.key = release_key();
    here.request.release_target = std::string(release_target());
    here.manager = detect_manager(here.request.target);
    here.release_build = crash::build_commit() != "unknown";
    here.container = in_container(here.request.target);
    if (auto dir = state_dir()) {
        here.state = std::move(dir).value();
    }
    return here;
}

std::optional<core::FileLock> lock_updates(const fs::path& state) {
    if (const auto error = core::create_private_directories(state)) {
        throw core::IoError("update::lock", state.string() + ": cannot create: " + error.message(),
                            "make its parent writable by this user");
    }
    return core::FileLock::try_lock(state / "update.lock");
}

std::string opt_out_variable() {
    for (const auto& [name, value] :
         {std::pair{"CI", std::getenv("CI")},
          std::pair{"DO_NOT_TRACK", std::getenv("DO_NOT_TRACK")},
          std::pair{"ULSP_NO_UPDATE_CHECK", std::getenv("ULSP_NO_UPDATE_CHECK")}}) {
        if (value != nullptr && *value != '\0') {
            return name;
        }
    }
    return "";
}

bool automatic_update_due(const Installed& here, WallTime now) {
    if (!here.state) {
        return false;
    }
    const auto state = load_state(*here.state);
    return state && decide(situation(here, state.value(), now)).check &&
           replaceable(here.request.target).access == ReplaceAccess::allowed;
}

std::optional<Hold> hold_now(const Installed& here) {
    if (!here.state) {
        return std::nullopt;
    }
    const core::Result<UpdateState> state = load_state(*here.state);
    if (!state) {
        return std::nullopt;
    }
    const Hold hold = decide(situation(here, state.value(), {})).hold;
    if (hold != Hold::none) {
        return hold;
    }
    const auto access = replaceable(here.request.target).access;
    return access == ReplaceAccess::failed
               ? std::optional<Hold>{}
               : std::optional(access == ReplaceAccess::denied ? Hold::read_only : Hold::none);
}

cli::Answer run_automatic(const Installed& here, WallTime now, cli::Output& out,
                          const DaemonLog& log) {
    out.doc.set(out.data, "path", out.doc.path(here.request.target));
    try {
        return run_in(state_of(here), here, now, out, log);
    } catch (const core::Error& e) { // nobody reads what this process prints
        log(core::LogLevel::warn, "automatic update: " + brief(e.problem()));
        throw;
    }
}

cli::Answer set_automatic(const Installed& here, bool on, cli::Output& out) {
    const fs::path dir = state_of(here);
    const UpdateState state = change_state(dir, [&](UpdateState& s) {
                                  s.automatic = on;
                                  if (on) {
                                      s.pinned.reset();
                                  }
                              }).value();
    const std::string file = state_file(dir).string();
    out.doc.set(out.data, "path", out.doc.string(file));
    cli::Answer answer =
        said(out, on ? "auto_on" : "auto_off",
             std::string("automatic updates ") + (on ? "on" : "off") + " (" + file + ")");
    if (const auto hold = on ? hold_now(here) : std::nullopt; hold && *hold != Hold::none) {
        answer.summary += ", but not for this ulsp: " +
                          reason(situation(here, state, {}), here.request.target, *hold);
    }
    return answer;
}

cli::UpdateStanding update_standing(const Installed& here) {
    cli::UpdateStanding out;
    const auto unknown = [&](const core::Error& e, const std::string& last_result = {}) {
        out.wrong = true;
        out.line = "not automatic: " + e.problem();
        out.line += last_result.empty() ? "" : "; last result: " + last_result;
        out.fix = e.fix();
        out.fill = [problem = e.problem(), last_result](rpc::MutDoc& doc, rpc::MutVal data) {
            doc.set(data, "automatic", doc.boolean(false));
            doc.set(data, "held_by", doc.string("unreadable"));
            doc.set(data, "reason", doc.string(problem));
            if (!last_result.empty()) {
                doc.set(data, "last_result", doc.string(last_result));
            }
        };
        return out;
    };
    if (!here.state) {
        return unknown(state_dir().error());
    }
    const core::Result<UpdateState> loaded = load_state(*here.state);
    if (!loaded) {
        return unknown(loaded.error());
    }
    const UpdateState& state = loaded.value();
    const Situation s = situation(here, state, {});
    Hold hold = decide(s).hold;
    bool busy_now = false;
    if (hold == Hold::none) {
        const auto probe = replaceable(here.request.target);
        if (probe.access == ReplaceAccess::failed) {
            return unknown(probe_error(here.request.target, probe), state.last_result);
        }
        if (probe.access == ReplaceAccess::denied) {
            hold = Hold::read_only;
        }
        busy_now = probe.access == ReplaceAccess::busy;
    }
    const std::string why = reason(s, here.request.target, hold);
    out.automatic = hold == Hold::none;
    out.line = out.automatic ? "automatic" : "not automatic: " + why;
    if (hold == Hold::manager) {
        out.line += "; update with: " + manager_update_advice(s.manager, s.current);
    } else if (hold == Hold::turned_off || hold == Hold::pinned) {
        out.line += "; `ulsp update --auto on` turns it on again";
    }
    if (out.automatic) {
        out.line +=
            state.last_check ? "; last check " + utc_text(*state.last_check) : "; no check yet";
    }
    if (!state.last_result.empty()) {
        out.line += (out.automatic ? ": " : "; last result: ") + state.last_result;
    }
    if (busy_now && state.last_result != kBusy) {
        out.line += "; " + std::string(kBusy);
    }
    if (state.last_update) {
        out.line += "; last automatic update " + state.last_update->from.to_string() + " to " +
                    state.last_update->to.to_string() + " at " + utc_text(state.last_update->at);
    }
    const bool major = state.next_major && *state.next_major > here.request.current;
    if (major && out.automatic) {
        out.line += "; " + state.next_major->to_string() +
                    " is out, a new major version: that one only a person installs";
        out.wrong = true;
        out.fix = "ulsp update";
    }
    out.fill = [state, hold, why, major](rpc::MutDoc& doc, rpc::MutVal data) {
        doc.set(data, "automatic", doc.boolean(hold == Hold::none));
        if (hold != Hold::none) {
            doc.set(data, "held_by", doc.string(to_string(hold)));
            doc.set(data, "reason", doc.string(why));
        }
        if (state.last_check) {
            doc.set(data, "last_check", doc.string(utc_text(*state.last_check)));
        }
        if (!state.last_result.empty()) {
            doc.set(data, "last_result", doc.string(state.last_result));
        }
        if (state.last_update) {
            const auto update = doc.object();
            doc.set(update, "from", doc.string(state.last_update->from.to_string()));
            doc.set(update, "to", doc.string(state.last_update->to.to_string()));
            doc.set(update, "at", doc.string(utc_text(state.last_update->at)));
            doc.set(data, "last_update", update);
        }
        if (major) {
            doc.set(data, "next_major", doc.string(state.next_major->to_string()));
        }
    };
    return out;
}
} // namespace ulsp::update
