#include "engine/update/auto_update.hpp"

#include "engine/core/one_line.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/core/utf8.hpp"
#include "engine/crash/build.hpp"
#include "engine/version.h"

#include <cstdlib>
#include <utility>

namespace ulsp::update {
namespace fs = std::filesystem;

namespace {

/// The process is there for this alone: a connection that never ends must not keep it.
constexpr std::chrono::minutes kPatience{30};

constexpr std::string_view kUnfinished = "started, and did not finish";
constexpr std::string_view kTurnOn = "ulsp update --auto on";

/// Everything `decide` looks at but what GitHub says.
Situation situation(const Installed& here, UpdateState state, WallTime now) {
    Situation s;
    s.current = here.request.current;
    s.release_build = here.release_build;
    s.container = here.container;
    s.manager = here.manager;
    s.in_version_directory = !version_directory(here.request.target).empty();
    s.writable = replaceable(here.request.target);
    s.opted_out_by = opt_out_variable();
    s.state = std::move(state);
    s.now = now;
    return s;
}

/// Why `s` is held, for a sentence.
std::string reason(const Situation& s, const fs::path& binary) {
    switch (decide(s).hold) {
    case Hold::none:
        return "";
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
        return "off since `ulsp update --version " +
               s.state.pinned.value_or(Version{}).to_string() + "`";
    }
    return "";
}

/// Short, one line and UTF-8, whatever it quotes: the state is JSON of a limited size.
std::string brief(const std::string& text) {
    constexpr std::size_t enough = 400;
    return std::string(core::utf8::head(core::utf8::repaired(core::one_line(text)), enough));
}

/// What one automatic check came to.
struct Outcome {
    std::string_view word; // `outcome` of `--json`
    std::string line;
    std::optional<Version> next_major;
    std::optional<UpdateState::Update> update;
    /// It looked at what there is, and has what it wanted of it.
    bool finished = true;
    bool failed = false;
};

std::optional<fs::file_time_type> written_at(const fs::path& file) {
    std::error_code error;
    const auto time = fs::last_write_time(file, error);
    return error ? std::nullopt : std::optional(time);
}

/// Why the binary that was written at `installed_at` is not to be replaced any more; "" when it is.
std::string overtaken(const Installed& here, const fs::path& dir, WallTime now,
                      std::optional<fs::file_time_type> installed_at) {
    const fs::path& binary = here.request.target;
    const core::Result<UpdateState> state = load_state(dir);
    if (!state) {
        return state.error().problem();
    }
    if (std::string held = reason(situation(here, state.value(), now), binary); !held.empty()) {
        return held;
    }
    return written_at(binary) == installed_at ? "" : binary.string() + " is another one by now";
}

Outcome given_up(const std::string& why) {
    return Outcome{"held", "given up: " + why, {}, {}, false};
}

/// Asks for the releases and installs the one the rules allow. After each wait the state is
/// read again, and before the binary is replaced it is looked at too: what a person did
/// meanwhile (`--auto off`, the install script with a newer version) stands.
core::Result<Outcome> look_and_install(const Installed& here, const fs::path& dir, WallTime now,
                                       std::ostream& progress) {
    UpdateRequest request = here.request;
    const auto installed_at = written_at(request.target);
    request.http.until = std::chrono::steady_clock::now() + kPatience;
    core::Result<std::vector<Release>> releases = recent_releases(request.api, request.http);
    if (!releases) {
        return core::fail(releases.error());
    }
    core::Result<UpdateState> state = load_state(dir);
    if (!state) {
        return core::fail(state.error());
    }
    Situation s = situation(here, std::move(state).value(), now);
    s.releases = std::move(releases).value();
    const Decision decision = decide(s);
    if (decision.hold != Hold::none) {
        return given_up(reason(s, request.target));
    }
    Outcome out{"up_to_date", "nothing newer to install", decision.next_major, {}};
    if (!decision.install) {
        return out;
    }
    std::string why;
    request.still_wanted = [&] {
        why = overtaken(here, dir, now, installed_at);
        return why.empty();
    };
    if (auto done = install_release(request, *decision.install, progress); !done) {
        if (done.error().code() == core::ErrorCode::cancelled) {
            return given_up(why);
        }
        return core::fail(done.error());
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

/// Throws what is wrong when there is none.
fs::path state_of(const Installed& here) {
    return here.state ? *here.state : state_dir().value();
}

/// `run_automatic` in the state directory `dir`.
cli::Answer run_in(const fs::path& dir, const Installed& here, WallTime now, cli::Output& out,
                   const DaemonLog& log) {
    const std::optional<core::FileLock> alone = lock_updates(dir);
    if (!alone) {
        return said(out, "busy", "another ulsp is updating now");
    }
    Situation s;
    Decision decision;
    // Before the request: one that never comes back is not made again by the next session, and
    // counts as one that failed.
    static_cast<void>(change_state(dir, [&](UpdateState& state) {
                          s = situation(here, state, now);
                          decision = decide(s);
                          if (decision.check) {
                              state.last_check = now;
                              state.last_result = kUnfinished;
                              ++state.failures;
                          }
                      }).value());
    if (decision.hold != Hold::none) {
        return said(out, "held", "no automatic update: " + reason(s, here.request.target));
    }
    if (!decision.check) {
        const WallTime last = s.state.last_check.value_or(now);
        return said(out, "not_due",
                    "no automatic update: the last check was at " + utc_text(last) +
                        ", the next one is due at " +
                        utc_text(last + wait_after(s.state.failures)));
    }
    core::Result<Outcome> looked = look_and_install(here, dir, now, out.progress);
    const Outcome done =
        looked ? std::move(looked).value()
               : Outcome{"failed", "failed: " + looked.error().problem(), {}, {}, false, true};
    log(done.failed ? core::LogLevel::warn : core::LogLevel::info,
        "automatic update: " + brief(done.line));
    static_cast<void>(change_state(dir, [&](UpdateState& state) {
                          state.last_result = brief(done.line);
                          if (done.finished) {
                              state.failures = 0;
                              state.next_major = done.next_major;
                          }
                          if (done.update) {
                              state.last_update = done.update;
                              state.skipped.reset(); // there is something newer now
                          }
                      }).value());
    cli::Answer answer = said(out, done.word, "automatic update: " + done.line);
    answer.exit = done.failed ? cli::Exit::internal : cli::Exit::ok;
    return answer;
}

/// The text, not the three numbers of version.h: they do not say `-beta.1`.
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
    const core::Result<UpdateState> state = load_state(*here.state);
    return state && decide(situation(here, state.value(), now)).check;
}

std::optional<Hold> hold_now(const Installed& here) {
    if (!here.state) {
        return std::nullopt;
    }
    const core::Result<UpdateState> state = load_state(*here.state);
    return state ? std::optional(decide(situation(here, state.value(), {})).hold) : std::nullopt;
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
    if (const std::string why = reason(situation(here, state, {}), here.request.target);
        on && !why.empty()) {
        answer.summary += ", but not for this ulsp: " + why;
    }
    return answer;
}

cli::UpdateStanding update_standing(const Installed& here) {
    cli::UpdateStanding out;
    const auto unknown = [&](const core::Error& e) {
        out.wrong = true;
        out.line = "not automatic: " + e.problem();
        out.fix = e.fix();
        out.fill = [problem = e.problem()](rpc::MutDoc& doc, rpc::MutVal data) {
            doc.set(data, "automatic", doc.boolean(false));
            doc.set(data, "held_by", doc.string("unreadable"));
            doc.set(data, "reason", doc.string(problem));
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
    const Hold hold = decide(s).hold;
    const std::string why = reason(s, here.request.target);
    out.automatic = hold == Hold::none;
    out.line = out.automatic ? "automatic" : "not automatic: " + why;
    if (hold == Hold::manager) {
        out.line += "; update with: " + manager_update_advice(s.manager, s.current);
    } else if (hold == Hold::turned_off || hold == Hold::pinned) {
        out.line += "; `" + std::string(kTurnOn) + "` turns it on again";
    }
    if (out.automatic) {
        out.line +=
            state.last_check ? "; last check " + utc_text(*state.last_check) : "; no check yet";
        out.line += state.last_result.empty() ? "" : ": " + state.last_result;
    }
    if (state.last_update) {
        out.line += "; last automatic update " + state.last_update->from.to_string() + " to " +
                    state.last_update->to.to_string() + " at " + utc_text(state.last_update->at);
    }
    // Known from the last check, and perhaps installed since by hand.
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
