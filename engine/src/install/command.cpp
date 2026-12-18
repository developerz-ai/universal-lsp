#include "engine/install/command.hpp"

#include "engine/install/installer.hpp"
#include "engine/install/plugin_command.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/notice.hpp"

#include <cstdlib>
#include <iostream>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

core::ConfigError bad_usage(const std::string& problem) {
    return core::ConfigError("ulsp install", problem, "run `ulsp install --help`");
}

std::string usage() {
    std::string clients;
    for (const std::string_view name : client_names()) {
        clients += (clients.empty() ? "" : "|") + std::string(name);
    }
    return "usage: ulsp install --client " + clients +
           " [--dry-run] [--hooks]\n"
           "       ulsp uninstall --client " +
           clients +
           " [--dry-run]\n"
           "\n"
           "Registers ulsp's MCP server (`ulsp serve --mcp`) in the client's\n"
           "user configuration, plus a short instructions block where the client reads one.\n"
           "Installing again updates an entry that another version of ulsp wrote.\n"
           "--dry-run prints the diff and writes nothing. uninstall restores each file\n"
           "byte for byte if it is unchanged since install, else removes only ulsp's entry.\n"
           "--hooks (claude only) also adds the fail-open PreToolUse hook on Grep/Glob to\n"
           "~/.claude/settings.json; uninstall takes it out again.\n";
}

std::optional<fs::path> env_path(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        return std::nullopt;
    }
    return fs::path(value);
}

core::Result<Environment> environment() {
    Environment env;
#if defined(_WIN32)
    env.platform = Platform::windows;
    const std::optional<fs::path> home = env_path("USERPROFILE");
#elif defined(__APPLE__)
    env.platform = Platform::macos;
    const std::optional<fs::path> home = env_path("HOME");
#else
    env.platform = Platform::linux_like;
    const std::optional<fs::path> home = env_path("HOME");
#endif
    if (!home || !home->is_absolute()) {
        return core::fail(core::ConfigError("ulsp install", "the home directory is not set",
                                            "set HOME (USERPROFILE on Windows)"));
    }
    env.home = *home;
    env.config = env_path("XDG_CONFIG_HOME").value_or(env.home / ".config");
    env.appdata = env_path("APPDATA").value_or(env.home / "AppData" / "Roaming");
    env.codex_home = env_path("CODEX_HOME").value_or(env.home / ".codex");
    return env;
}

int report(const core::Error& error) {
    std::cerr << "ulsp: " << error.what() << '\n';
    return error.code() == core::ErrorCode::config ? 2 : 1;
}

} // namespace

core::Result<InstallCommand> parse_install_command(std::span<const std::string_view> args) {
    InstallCommand command;
    command.uninstall = args.front() == "uninstall";
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--help" || args[i] == "-h") {
            command.help = true;
        } else if (args[i] == "--dry-run") {
            command.dry_run = true;
        } else if (args[i] == "--hooks") {
            command.hooks = true;
        } else if (args[i] == "--client" && i + 1 < args.size()) {
            command.client = std::string(args[++i]);
        } else {
            return core::fail(
                bad_usage("unknown or incomplete option '" + std::string(args[i]) + "'"));
        }
    }
    if (!command.help && command.client.empty()) {
        return core::fail(bad_usage("--client is required"));
    }
    return command;
}

LaunchCommand launch_command(const fs::path& executable) {
    // The shared daemon (ADR 0013): sessions on one workspace root share one index.
    const std::vector<std::string> serve{"serve", "--mcp"};
    if (update::detect_manager(executable) == update::Manager::npm) {
        std::vector<std::string> args{"-y", "@developerz.ai/ulsp"};
        args.insert(args.end(), serve.begin(), serve.end());
        return {"npx", std::move(args)};
    }
    return {executable.string(), serve};
}

std::string entries_after_update(bool replaced) {
    const auto env = environment();
    const auto self = update::current_executable();
    const auto state = update::state_dir();
    if (!env || !self || !state) {
        return {};
    }
    const fs::path records = state.value() / "install";
    // This process is the replaced version: what the new one writes, only it knows.
    const auto clients = replaced
                             ? installed_clients(records)
                             : outdated_clients(env.value(), launch_command(self.value()), records);
    std::string names;
    for (const std::string& client : clients) {
        names += (names.empty() ? "" : ", ") + client;
    }
    if (names.empty()) {
        return {};
    }
    return (replaced ? "set up by an earlier version, perhaps with an outdated entry: "
                     : "with an outdated ulsp entry: ") +
           names + "; `ulsp install --client <name>` updates it\n";
}

core::Result<std::string> settle_before_rollback() {
    const auto state = update::state_dir();
    if (!state) {
        return core::fail(state.error());
    }
    return settle_installs(state.value() / "install");
}

std::optional<int> run_install_command(std::span<const std::string_view> args) {
    if (!args.empty() && args.front() == "plugin") {
        return run_plugin_command(args);
    }
    if (args.empty() || (args.front() != "install" && args.front() != "uninstall")) {
        return std::nullopt;
    }
    core::Result<InstallCommand> parsed = parse_install_command(args);
    if (!parsed) {
        std::cerr << parsed.error().what() << "\n\n" << usage();
        return 2;
    }
    const InstallCommand& command = parsed.value();
    if (command.help) {
        std::cout << usage();
        return 0;
    }
    try {
        core::Result<Environment> env = environment();
        if (!env) {
            return report(env.error());
        }
        core::Result<fs::path> self = update::current_executable();
        if (!self) {
            return report(self.error());
        }
        // Uninstall always plans the hook: it removes it only if install wrote it.
        core::Result<fs::path> state = update::state_dir();
        if (!state) {
            return report(state.error());
        }
        const fs::path records = state.value() / "install";
        const LaunchCommand launch = launch_command(self.value());
        core::Result<ClientPlan> plan =
            command.uninstall
                ? plan_client(command.client, env.value(), launch, command.client == "claude")
                : plan_install(command.client, env.value(), launch, command.hooks);
        if (!plan) {
            return report(plan.error());
        }
        core::Result<std::string> done =
            command.uninstall ? uninstall_client(plan.value(), records, command.dry_run)
                              : install_client(plan.value(), records, command.dry_run);
        if (!done) {
            return report(done.error());
        }
        std::cout << done.value();
        return 0;
    } catch (const core::Error& e) {
        return report(e);
    }
}

} // namespace ulsp::install
