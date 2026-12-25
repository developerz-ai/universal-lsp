#include "engine/install/command.hpp"

#include "config_recovery.hpp"
#include "engine/cache/workspace_root.hpp"
#include "engine/core/stdio.hpp"
#include "engine/install/installer.hpp"
#include "engine/install/project_entry.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/state.hpp"
#include "file_edit.hpp"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <system_error>
#include <variant>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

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

/// Whom the command is for: `--client`s, or everyone who works on the repository.
bool for_project(const cli::Parsed& parsed) {
    const bool project = parsed.has("--project");
    const std::string verb = "`" + parsed.command->name() + "`";
    if (project == parsed.has("--client")) {
        throw cli::UsageError(
            project ? "--client and --project exclude each other" : verb + " needs --client",
            project ? "run it once for each"
                    : "one of claude, codex, cursor, opencode, zed, vscode; or pass --project, "
                      "which is for all who work on this repository",
            parsed.command);
    }
    if (project && parsed.has("--hooks")) {
        throw cli::UsageError("--hooks is for --client claude",
                              "drop it: a repository's hooks are in its .claude/settings.json",
                              parsed.command);
    }
    if (!project && parsed.has("--root")) {
        throw cli::UsageError("--root is for --project",
                              "drop it: a client's configuration is yours, in every repository",
                              parsed.command);
    }
    return project;
}

/// What the client's file says about ulsp; `recorded`: `ulsp install` wrote it.
cli::ClientSetup setup_of(const ClientPlan& plan, bool recorded) {
    using State = cli::ClientSetup::State;
    const FileEdit& server = plan.edits.front(); // the MCP entry; the rest only helps
    cli::ClientSetup setup{plan.client, State::absent, server.file, {}};
    for (const FileEdit& edit : plan.edits) {
        if (const auto left = leftover_of(edit.file); left && setup.leftover.empty()) {
            setup.leftover = left->previous;
        }
    }
    std::error_code error;
    if (!fs::exists(setup.file, error)) {
        const auto left = leftover_of(setup.file);
        setup.state = left && !left->finished ? State::interrupted : State::absent;
        return setup;
    }
    const auto unreadable = [&setup](std::string problem) {
        setup.state = State::unreadable;
        setup.problem = std::move(problem);
        return setup;
    };
    const auto text = core::read_file(setup.file);
    if (!text) {
        return unreadable("it cannot be read");
    }
    const auto entry = entry_text(server, *text);
    if (!entry) {
        return unreadable(entry.error().problem());
    }
    if (const auto* block = std::get_if<BlockEdit>(&server.edit)) {
        const auto rest = remove_block(*text, block->markers);
        const auto found = rest ? detail::place_for_table(rest.value(), block->table)
                                : core::Result<detail::TomlPlace>(core::fail(rest.error()));
        if (!found) {
            return unreadable(found.error().problem());
        }
        using Place = detail::TomlPlace::State;
        const auto& [state, line] = found.value();
        if (entry.value() && state != Place::open) { // up to 1.2.0 the block went in all the same
            return unreadable("line " + std::to_string(line) +
                              " is in the way of its ulsp block, so the file cannot be read");
        }
        if (state == Place::defined) {
            setup.state = State::by_hand; // the same table, outside a block of ours
            return setup;
        }
    }
    if (const std::optional<std::string>& own = entry.value()) {
        setup.state = recorded ? State::current : State::by_hand;
        if (plan.client == "claude") { // the one that reads .mcp.json too
            setup.starts = command_line_of(*own);
        }
    }
    return setup;
}

/// What to say under an install that leaves Claude Code with two ulsp entries in `root`.
std::string note_two_entries(const fs::path& root) {
    const auto env = environment();
    const auto self = update::current_executable();
    if (!env || !self) {
        return {};
    }
    const auto plan = plan_client("claude", env.value(), launch_command(self.value()));
    const auto two = cli::two_entries(setup_of(plan.value(), true), project_entry(root));
    return two ? "note: " + two->problem + "; " + two->advice + "\n" : "";
}

cli::Answer run_for_project(const cli::Parsed& parsed, const fs::path& state, cli::Output& out) {
    const bool uninstall = parsed.command->verb == "uninstall";
    const bool dry_run = parsed.has("--dry-run");
    std::error_code ec;
    fs::path root;
    if (const auto named = parsed.value("--root")) {
        root = fs::absolute(*named, ec).lexically_normal();
    } else {
        root = cache::workspace_root_of(fs::current_path(ec)).root;
    }
    if (!fs::is_directory(root, ec)) {
        throw cli::UsageError("the repository '" + root.string() + "' is not a directory",
                              "pass an existing one as --root", parsed.command);
    }
    const fs::path recoveries = state / "recoveries";
    cli::Answer answer;
    answer.text = uninstall ? uninstall_project(root, recoveries, dry_run).value()
                            : install_project(root, recoveries, dry_run).value();
    if (!uninstall && !dry_run) {
        answer.text += note_two_entries(root);
    }
    answer.summary = std::string(dry_run ? "dry run: " : "") +
                     (uninstall ? "uninstalled from " : "installed for ") + root.string();
    auto& doc = out.doc;
    const auto project = doc.object();
    doc.set(project, "file", doc.path(root / ".mcp.json"));
    doc.set(project, "report", doc.string(answer.text));
    doc.set(out.data, "dry_run", doc.boolean(dry_run));
    doc.set(out.data, "clients", doc.array());
    doc.set(out.data, "project", project);
    return answer;
}

} // namespace

LaunchCommand launch_command(const fs::path& executable) {
    // The shared daemon (ADR 0013): sessions on one workspace root share one index.
    const std::vector<std::string> serve{"serve", "--mcp"};
    if (update::detect_manager(executable) == update::Manager::npm) {
        std::vector<std::string> args{"-y", std::string(update::kNpmLatest)};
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

std::vector<cli::ClientSetup> client_setups(const Environment& env, const LaunchCommand& launch,
                                            const fs::path& records) {
    const auto installed = installed_clients(records);
    const auto outdated = outdated_clients(env, launch, records);
    const auto in = [](const std::vector<std::string>& clients, std::string_view name) {
        return std::ranges::find(clients, name) != clients.end();
    };
    std::vector<cli::ClientSetup> out;
    for (const std::string_view name : client_names()) {
        // The hook's file too: an edit of it may have been killed.
        out.push_back(setup_of(plan_client(name, env, launch, name == "claude").value(),
                               in(installed, name)));
        if (in(outdated, name)) {
            out.back().state = cli::ClientSetup::State::outdated;
        }
    }
    return out;
}

std::vector<cli::ClientSetup> client_setups() {
    return client_setups(environment().value(),
                         launch_command(update::current_executable().value()),
                         update::state_dir().value() / "install");
}

cli::Answer run_install(const cli::Parsed& parsed, cli::Output& out) {
    if (for_project(parsed)) {
        return run_for_project(parsed, update::state_dir().value(), out);
    }
    const bool uninstall = parsed.command->verb == "uninstall";
    const bool dry_run = parsed.has("--dry-run");
    const auto known = environment();
    const Environment& env = known.value();
    const fs::path records = update::state_dir().value() / "install";
    const LaunchCommand launch = launch_command(update::current_executable().value());

    auto& doc = out.doc;
    const auto list = doc.array();
    cli::Answer answer;
    std::string names;
    for (const std::string& client : parsed.values("--client")) {
        // Uninstall always plans the hook: it removes it only if install wrote it.
        const ClientPlan plan =
            uninstall ? plan_client(client, env, launch, client == "claude").value()
                      : plan_install(client, env, launch, parsed.has("--hooks")).value();
        std::string report = uninstall ? uninstall_client(plan, records, dry_run).value()
                                       : install_client(plan, records, dry_run).value();
        if (client == "claude" && !uninstall && !dry_run) {
            std::error_code ec;
            report += note_two_entries(cache::workspace_root_of(fs::current_path(ec)).root);
        }
        const auto item = doc.object();
        const auto files = doc.array();
        for (const FileEdit& edit : plan.edits) {
            doc.push(files, doc.path(edit.file));
        }
        doc.set(item, "client", doc.string(client));
        doc.set(item, "files", files);
        doc.set(item, "report", doc.string(report));
        doc.push(list, item);
        answer.text += report;
        names += (names.empty() ? "" : ", ") + client;
    }
    doc.set(out.data, "dry_run", doc.boolean(dry_run));
    doc.set(out.data, "clients", list);
    answer.summary = std::string(dry_run ? "dry run: " : "") +
                     (uninstall ? "uninstalled from " : "installed for ") + names;
    return answer;
}

} // namespace ulsp::install
