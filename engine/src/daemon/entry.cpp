#include "engine/daemon/entry.hpp"

#include "daemon/control_response.hpp"
#include "daemon/server.hpp"
#include "daemon/shim.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/file_lock.hpp"
#include "engine/crash/crash.hpp"
#include "engine/crash/files.hpp"
#include "engine/daemon/service.hpp"
#include "engine/daemon/socket_activation.hpp"
#include "engine/runner/runner.hpp"
#include "engine/session/front_end.hpp"
#include "engine/session/serve_settings.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <string>
#include <system_error>
#include <utility>

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr auto runner_maintenance = 1s;
constexpr auto quiet_tick = 100ms;

session::RegistryOptions registry_options(const session::ServeSettings& settings,
                                          const core::Clock& clock, core::Logger& log) {
    session::RegistryOptions options;
    options.host.clock = &clock;
    options.host.log = &log;
    options.host.cache_env = cache::cache_env_from_environment();
    options.host.git_env = workspace::GitEnv::from_environment();
    options.host.tick = quiet_tick;
    options.host.threads = settings.threads;
    options.memory_budget = settings.memory_budget;
    options.grace = settings.grace;
    options.idle = settings.idle;
    return options;
}

fs::path daemon_log(const fs::path& cache_base) {
    return cache_base / "daemon.log";
}

int run_runner(rpc::Protocol protocol) {
    crash::set_process("runner", rpc::to_string(protocol));
    const core::SystemClock clock;
    core::LogConfig quiet;
    quiet.min_level = core::LogLevel::warn;
    core::Logger log(quiet, clock); // stderr: stdout is the protocol
    session::WorkspaceRegistry registry(
        registry_options(session::serve_settings_from_environment(), clock, log));
    const session::RegistryJanitor janitor(registry, runner_maintenance);
    const session::ProcessInfo process{"runner", process_id(), clock.now(), &clock};
    std::error_code ec;
    const session::FrontEndContext context{&registry, &process, fs::current_path(ec)};
    return runner::run_stdio(protocol, [&context](rpc::Dispatcher& dispatcher) {
        return session::make_front_end(dispatcher, context);
    });
}

int run_daemon() {
    crash::set_process("daemon");
    const core::SystemClock clock;
    const session::ServeSettings settings = session::serve_settings_from_environment();
    DaemonConfig config;
    config.cache_ttl = settings.cache_ttl;
    config.paths = daemon_paths_from_environment();
    cache::ensure_private_dir(config.paths.dir);
    config.inherited_socket = activated_socket(config.paths.socket);
    const fs::path log_dir = cache::cache_base(cache::cache_env_from_environment());
    cache::ensure_private_dir(log_dir);
    core::LogConfig log_config;
    log_config.file = daemon_log(log_dir); // size-capped and rotated (core/log.hpp)
    core::Logger log(log_config, clock);
    config.cache_base = log_dir;
    auto instance = core::FileLock::try_lock(config.paths.instance_lock);
    if (!instance && !config.inherited_socket) {
        log.log(core::LogLevel::info, "another daemon holds the instance lock; exiting");
        return 0;
    }
    if (!instance) {
        // It listened here before the manager did, and serves the sessions it has. Nobody else
        // reaches it, and the manager would start us again for the client that waits.
        log.log(core::LogLevel::info, "another daemon holds the instance lock; serving beside it");
    }
    config.registry = registry_options(settings, clock, log);
    config.idle_exit = settings.idle_exit;
    config.maintenance =
        std::min({config.maintenance, config.registry.grace, config.registry.idle});
    return serve_daemon(std::move(config), std::move(instance), log, clock);
}

/// Starts the update this session is due, if any, as a process of its own: this one makes no
/// connection. The client hears of nothing that goes wrong.
void start_update(const std::function<bool()>& due) {
    try {
        if (due && due()) {
            spawn_detached(self_executable(), run_update_errand);
        }
    } catch (const std::exception& e) {
        log_beside_daemon(core::LogLevel::warn,
                          std::string("no automatic update could start: ") + e.what());
    }
}

cli::Answer serve(const cli::Parsed& parsed, const std::function<bool()>& update_due) {
    const auto protocol = parsed.has("--lsp") ? rpc::Protocol::lsp : rpc::Protocol::mcp;
    cli::Answer done;
    done.raw = true; // stdout was the protocol's
    if (parsed.has("--no-daemon")) {
        done.exit = static_cast<cli::Exit>(run_runner(protocol));
        return done;
    }
    crash::set_process("shim", rpc::to_string(protocol));
    // The daemon reads these itself, where nobody sees it refuse them.
    static_cast<void>(session::serve_settings_from_environment());
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    done.exit = static_cast<cli::Exit>(
        run_shim(protocol, ec ? fs::path("/") : cwd, [&] { start_update(update_due); }));
    return done;
}

cli::Answer not_running(cli::Output& out) {
    const fs::path socket = daemon_paths_from_environment().socket;
    out.doc.set(out.data, "running", out.doc.boolean(false));
    out.doc.set(out.data, "socket", out.doc.path(socket));
    cli::Answer answer;
    answer.exit = cli::Exit::verdict_false;
    answer.summary = "daemon: not running (" + socket.string() + ")";
    return answer;
}

/// The daemon is there and could not say (detail::control_text).
[[noreturn]] void could_not_answer(const ControlReply& reply, std::string_view why) {
    throw cli::VerbFailure(cli::Exit::internal,
                           "the daemon (" + reply.version +
                               ") could not answer: " + std::string(why.substr(0, why.find('\n'))),
                           "it goes on serving; run `ulsp report`");
}

/// Fills `data` with what the daemon answers to `<command> --json`.
void copy_reply(const ControlReply& reply, cli::Output& out) {
    if (reply.text.starts_with("unknown command")) {
        throw cli::VerbFailure(cli::Exit::internal,
                               "the running daemon (" + reply.version + ") has no --json",
                               "`ulsp daemon stop`: the next client starts this version's");
    }
    const auto doc = rpc::JsonDoc::parse(reply.text);
    if (const auto error = doc.root().field("error"); error.present()) {
        could_not_answer(reply, error.as_string());
    }
    yyjson_obj_iter iter = yyjson_obj_iter_with(doc.root().raw());
    for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&iter)) != nullptr;) {
        const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
        out.doc.set(out.data, name, out.doc.copy(doc.root().field(name)));
    }
}

/// What the daemon says to `daemon status`, `stats` or `stop`.
cli::Answer control(const cli::Parsed& parsed, cli::Output& out) {
    const std::string command(parsed.command->sub);
    const bool json = parsed.has("--json");
    const auto reply = ask_control(json && command != "stop" ? command + " --json" : command);
    if (!reply) {
        return not_running(out);
    }
    cli::Answer answer;
    out.doc.set(out.data, "running", out.doc.boolean(true));
    out.doc.set(out.data, "socket", out.doc.path(daemon_paths_from_environment().socket));
    answer.text = reply->text;
    if (command == "stop") {
        answer.summary =
            "the daemon (" + reply->version + ") finishes what it is answering and exits";
        return answer;
    }
    answer.summary = "the daemon (" + reply->version + ") is running";
    if (reply->text.starts_with(detail::control_error)) {
        could_not_answer(*reply, reply->text.substr(detail::control_error.size()));
    }
    if (json) {
        copy_reply(*reply, out);
    }
    return answer;
}

/// Adds to `answer` that the daemon (or any ulsp) crashed since the last time. No daemon
/// running is when somebody asks.
void tell_of_a_crash(cli::Answer& answer, cli::Output& out) {
    const auto base = cache::cache_base(cache::cache_env_from_environment());
    const auto crash = crash::new_crash_notice(crash::crash_dir(base));
    if (!crash) {
        return;
    }
    if (answer.text.empty()) {
        answer.text = answer.summary + "\n";
    }
    answer.text += *crash + "\n";
    answer.next.emplace_back("ulsp report");
    out.doc.set(out.data, "crash", out.doc.string(*crash));
}

/// Adds to `answer` whether this ulsp keeps itself up to date. The file knows, not the daemon.
void tell_of_updates(const std::function<cli::UpdateStanding()>& updates, cli::Answer& answer,
                     cli::Output& out) {
    if (!updates) {
        return;
    }
    if (answer.text.empty()) {
        answer.text = answer.summary + "\n";
    }
    try {
        const cli::UpdateStanding standing = updates();
        answer.text += "updates: " + standing.line + "\n";
        const auto data = out.doc.object();
        standing.fill(out.doc, data);
        out.doc.set(out.data, "updates", data);
    } catch (const core::Error& e) { // which is no reason not to tell of the daemon
        answer.text += "updates: not automatic: " + e.problem() + "\n";
    }
}

cli::Answer daemon_command(const cli::Parsed& parsed, cli::Output& out,
                           const std::function<cli::UpdateStanding()>& updates) {
    if (parsed.command->sub != "run") {
        cli::Answer answer = control(parsed, out);
        if (parsed.command->sub == "status") {
            tell_of_updates(updates, answer, out);
            tell_of_a_crash(answer, out);
        }
        return answer;
    }
    cli::Answer done;
    done.raw = true;
    done.exit = static_cast<cli::Exit>(run_daemon());
    return done;
}

/// For `ulsp report` and `ulsp doctor`, which must not hang on a daemon that does.
std::string ask_daemon(std::string_view command) {
    constexpr auto patience = 3s;
    try {
        const auto reply = ask_control(command, patience);
        return reply ? reply->text
                     : "daemon: not running (" + daemon_paths_from_environment().socket.string() +
                           ")\n";
    } catch (const core::Error& e) {
        return "daemon: " + e.problem() + "\n";
    }
}

} // namespace

void record_crashes() noexcept {
    try {
        crash::install(crash::crash_dir(cache::cache_base(cache::cache_env_from_environment())));
    } catch (const std::exception&) {
        return; // no state directory to write to: the command itself says which variable is missing
    }
}

void log_beside_daemon(core::LogLevel level, std::string_view message) noexcept {
    try {
        core::LogConfig config;
        config.file = daemon_log(cache::cache_base(cache::cache_env_from_environment()));
        config.max_file_bytes = std::numeric_limits<std::uint64_t>::max(); // only its owner rotates
        const core::SystemClock clock;
        core::Logger(config, clock).log(level, message);
    } catch (const std::exception&) {
        return; // no daemon ever ran here: there is no log to add to
    }
}

int run_main(std::span<const std::string_view> args, cli::Outside outside) {
    outside.ask_daemon = ask_daemon;
    outside.handlers.emplace("serve", [due = outside.update_due](const auto& parsed, auto&) {
        return serve(parsed, due);
    });
    outside.handlers.emplace("daemon", [updates = outside.updates](const auto& parsed, auto& out) {
        return daemon_command(parsed, out, updates);
    });
    outside.handlers.emplace("service", run_service);
    return cli::run_main(args, std::move(outside));
}

} // namespace ulsp::daemon
