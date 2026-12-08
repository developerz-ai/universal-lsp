#include "engine/daemon/entry.hpp"

#include "daemon/server.hpp"
#include "daemon/shim.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/cli/cli.hpp"
#include "engine/daemon/service.hpp"
#include "engine/daemon/socket_activation.hpp"
#include "engine/runner/command_line.hpp"
#include "engine/session/front_end.hpp"

#include <charconv>
#include <cstdlib>
#include <iostream>
#include <string>
#include <system_error>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr auto runner_maintenance = 1s;
constexpr auto quiet_tick = 100ms;

session::RegistryOptions registry_options(const core::Clock& clock, core::Logger& log) {
    session::RegistryOptions options;
    options.host.registry = &analysis::parse::LanguageRegistry::builtin();
    options.host.clock = &clock;
    options.host.log = &log;
    options.host.cache_env = cache::cache_env_from_environment();
    options.host.git_env = workspace::GitEnv::from_environment();
    options.host.tick = quiet_tick;
    options.memory_budget = session::memory_budget(std::getenv("ULSP_MEMORY_BUDGET"));
    options.grace = duration_from_env("ULSP_WORKSPACE_GRACE_MS",
                                      std::getenv("ULSP_WORKSPACE_GRACE_MS"), options.grace);
    return options;
}

std::int64_t pid() {
#if defined(_WIN32)
    return ::_getpid();
#else
    return ::getpid();
#endif
}

int run_runner(rpc::Protocol protocol) {
    const core::SystemClock clock;
    core::LogConfig quiet;
    quiet.min_level = core::LogLevel::warn;
    core::Logger log(quiet, clock); // stderr: stdout is the protocol
    session::WorkspaceRegistry registry(registry_options(clock, log));
    const session::RegistryJanitor janitor(registry, runner_maintenance);
    const session::ProcessInfo process{"runner", pid(), clock.now(), &clock};
    std::error_code ec;
    const session::FrontEndContext context{&registry, &process, fs::current_path(ec)};
    return runner::run_stdio(protocol, [&context](rpc::Dispatcher& dispatcher) {
        return session::make_front_end(dispatcher, context);
    });
}

int run_daemon() {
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
    config.maintenance = std::min(config.maintenance, config.registry.grace);
    return serve_daemon(std::move(config), std::move(*instance), log, clock);
}

int run_daemon_command(std::span<const std::string_view> args) {
    if (args.size() == 1 && args[0] == "run") {
        return run_daemon();
    }
    if (args.size() == 1 && (args[0] == "status" || args[0] == "stats" || args[0] == "stop")) {
        return run_control(args[0], std::cout);
    }
    std::cerr << "usage: ulsp daemon run|status|stats|stop\n";
    return 2;
}

} // namespace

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
            return cli::run_main(args);
        }
        const auto command = runner::parse_command_line(args);
        if (!command) {
            std::cerr << command.error().what() << "\n\n" << runner::usage();
            return 2;
        }
        if (command.value().no_daemon) {
            return run_runner(command.value().protocol);
        }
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
