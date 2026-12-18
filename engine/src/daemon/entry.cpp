#include "engine/daemon/entry.hpp"

#include "daemon/server.hpp"
#include "daemon/shim.hpp"
#include "daemon/spawn.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/cli/cli.hpp"
#include "engine/crash/crash.hpp"
#include "engine/crash/files.hpp"
#include "engine/daemon/service.hpp"
#include "engine/daemon/socket_activation.hpp"
#include "engine/runner/command_line.hpp"
#include "engine/session/front_end.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr auto runner_maintenance = 1s;
constexpr auto quiet_tick = 100ms;

session::RegistryOptions registry_options(const core::Clock& clock, core::Logger& log) {
    session::RegistryOptions options;
    options.host.clock = &clock;
    options.host.log = &log;
    options.host.cache_env = cache::cache_env_from_environment();
    options.host.git_env = workspace::GitEnv::from_environment();
    options.host.tick = quiet_tick;
    options.memory_budget = session::memory_budget(std::getenv("ULSP_MEMORY_BUDGET"));
    options.grace = duration_from_env("ULSP_WORKSPACE_GRACE_MS",
                                      std::getenv("ULSP_WORKSPACE_GRACE_MS"), options.grace);
    options.idle = duration_from_env("ULSP_WORKSPACE_IDLE_MS",
                                     std::getenv("ULSP_WORKSPACE_IDLE_MS"), options.idle);
    return options;
}

int run_runner(rpc::Protocol protocol) {
    crash::set_process("runner", rpc::to_string(protocol));
    const core::SystemClock clock;
    core::LogConfig quiet;
    quiet.min_level = core::LogLevel::warn;
    core::Logger log(quiet, clock); // stderr: stdout is the protocol
    session::WorkspaceRegistry registry(registry_options(clock, log));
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
    DaemonConfig config;
    config.cache_ttl = cache::cache_ttl_from_env(std::getenv("ULSP_CACHE_TTL"));
    config.paths = daemon_paths_from_environment();
    cache::ensure_private_dir(config.paths.dir);
    config.inherited_socket = activated_socket(config.paths.socket);
    const fs::path log_dir = cache::cache_base(cache::cache_env_from_environment());
    cache::ensure_private_dir(log_dir);
    core::LogConfig log_config;
    log_config.file = log_dir / "daemon.log"; // size-capped and rotated (core/log.hpp)
    core::Logger log(log_config, clock);
    config.cache_base = log_dir;
    auto instance = FileLock::try_lock(config.paths.instance_lock);
    if (!instance) {
        log.log(core::LogLevel::info, "another daemon holds the instance lock; exiting");
        return 0;
    }
    config.registry = registry_options(clock, log);
    config.idle_exit = idle_exit_from_env(std::getenv("ULSP_DAEMON_IDLE_EXIT_MS"));
    config.maintenance =
        std::min({config.maintenance, config.registry.grace, config.registry.idle});
    return serve_daemon(std::move(config), std::move(*instance), log, clock);
}

/// `daemon status`, `stats` or `stop`; after `status`, that the daemon (or any ulsp)
/// crashed since the last time, which is when somebody asks.
int run_control_command(std::string_view command) {
    const int code = run_control(command, std::cout);
    if (command == "status") {
        const auto base = cache::cache_base(cache::cache_env_from_environment());
        if (const auto crash = crash::new_crash_notice(crash::crash_dir(base))) {
            std::cout << *crash << '\n';
        }
    }
    return code;
}

/// For `ulsp report`, which must not hang on a daemon that does.
std::string ask_daemon(std::string_view command) {
    constexpr auto patience = 3s;
    std::ostringstream out;
    try {
        (void)run_control(command, out, patience);
    } catch (const core::Error& e) {
        return "daemon: " + e.problem() + "\n";
    }
    return out.str();
}

int run_daemon_command(std::span<const std::string_view> args) {
    if (args.size() == 1 && args[0] == "run") {
        return run_daemon();
    }
    if (args.size() == 1 && (args[0] == "status" || args[0] == "stats" || args[0] == "stop")) {
        return run_control_command(args[0]);
    }
    std::cerr << "usage: ulsp daemon run|status|stats|stop\n";
    return 2;
}

} // namespace

void record_crashes() noexcept {
    try {
        crash::install(crash::crash_dir(cache::cache_base(cache::cache_env_from_environment())));
    } catch (const std::exception&) {
        return; // no state directory to write to: the command itself says which variable is missing
    }
}

std::chrono::milliseconds duration_from_env(const char* name, const char* value,
                                            std::chrono::milliseconds fallback) {
    if (value == nullptr) {
        return fallback;
    }
    const std::string_view text(value);
    std::int64_t ms = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), ms);
    if (ec != std::errc{} || end != text.data() + text.size() || ms <= 0) {
        throw core::ConfigError("daemon environment",
                                std::string(name) + "='" + std::string(text) +
                                    "' is not a positive number of milliseconds",
                                "set it to e.g. 60000, or unset it");
    }
    return std::chrono::milliseconds{ms};
}

std::chrono::milliseconds idle_exit_from_env(const char* value) {
    if (value != nullptr && std::string_view(value) == "0") {
        return std::chrono::milliseconds{0};
    }
    return duration_from_env("ULSP_DAEMON_IDLE_EXIT_MS", value, default_idle_exit);
}

int run_main(std::span<const std::string_view> args) {
    try {
        if (!args.empty() && args[0] == "daemon") {
            return run_daemon_command(args.subspan(1));
        }
        if (!args.empty() && args[0] == "service") {
            return run_service_command(args.subspan(1), std::cout);
        }
        if (args.empty() || args[0] != "serve") {
            return cli::run_main(args, ask_daemon);
        }
        const auto command = runner::parse_command_line(args);
        if (!command) {
            std::cerr << command.error().what() << "\n\n" << runner::usage();
            return 2;
        }
        if (command.value().no_daemon) {
            return run_runner(command.value().protocol);
        }
        crash::set_process("shim", rpc::to_string(command.value().protocol));
        std::error_code ec;
        const fs::path cwd = fs::current_path(ec);
        return run_shim(command.value().protocol, ec ? fs::path("/") : cwd);
    } catch (const core::ConfigError& e) {
        std::cerr << "ulsp: " << e.what() << '\n';
        return 2;
    } catch (const core::Error& e) {
        std::cerr << "ulsp: " << e.what() << '\n';
        return 1;
    }
}

} // namespace ulsp::daemon
