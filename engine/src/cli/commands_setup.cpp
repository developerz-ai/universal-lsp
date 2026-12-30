// Serving agents and editors, and setting ulsp up.
#include "cli/command_rows.hpp"

namespace ulsp::cli::rows {
namespace {

constexpr std::string_view serve_group = "Serving agents and editors";
constexpr std::string_view setup_group = "Setup";

Flag dry_run_flag(std::string_view help) {
    return {.name = "--dry-run", .help = help};
}

Flag client_flag(std::string_view help) {
    return {.name = "--client",
            .help = help,
            .type = Value::text,
            .value = "<name>",
            .choices = {"claude", "codex", "cursor", "opencode", "zed", "vscode"},
            .repeatable = true};
}

/// What --project is about, for `install` and `uninstall`.
std::vector<Flag> shared_flags(std::string_view help) {
    return {{.name = "--project", .help = help},
            {.name = "--root",
             .help = "with --project: the repository",
             .type = Value::path,
             .value = "<dir>",
             .fallback = "the one this directory is in"}};
}

std::vector<Flag> install_flags() {
    std::vector<Flag> flags{
        client_flag("the client to set up; may be given again"),
        {.name = "--hooks", .help = "claude: also the Grep/Glob hook in ~/.claude/settings.json"}};
    for (Flag& flag : shared_flags("the repository instead: .mcp.json, for all who work on it")) {
        flags.push_back(std::move(flag));
    }
    flags.push_back(dry_run_flag("print the diff, write nothing"));
    flags.push_back(json_flag());
    return flags;
}

std::vector<Flag> uninstall_flags() {
    std::vector<Flag> flags{client_flag("the client to clean; may be given again")};
    for (Flag& flag : shared_flags("the repository instead: its .mcp.json")) {
        flags.push_back(std::move(flag));
    }
    flags.push_back(dry_run_flag("print the diff, write nothing"));
    flags.push_back(json_flag());
    return flags;
}

std::vector<Flag> project_flags() {
    return {{.name = "--root",
             .help = "the project holding ulsp.lock",
             .type = Value::path,
             .value = "<dir>",
             .fallback = "the one this directory is in"},
            json_flag()};
}

Operand plugin_name(bool required) {
    return {.name = "name", .help = "as `ulsp plugin list` shows it", .required = required};
}

} // namespace

std::vector<Command> setup_commands() {
    return {
        {.verb = "serve",
         .group = serve_group,
         .summary = "answer an agent (MCP) or an editor (LSP) over stdin and stdout",
         .details = "Through the shared daemon, started on first use. With --no-daemon in this\n"
                    "process, which exits when stdin closes and leaves only the cache behind.\n"
                    "The repository is the one it is started in, unless the client names another.",
         .flags = {{.name = "--mcp", .help = "the Model Context Protocol", .group = "protocol"},
                   {.name = "--lsp", .help = "the Language Server Protocol", .group = "protocol"},
                   {.name = "--no-daemon", .help = "serve from this process"},
                   {.name = "--json",
                    .help = {},
                    .refused = "stdout carries the protocol: drop --json"},
                   {.name = "--root",
                    .help = {},
                    .type = Value::text,
                    .refused = "start it in the repository, or pass `projectPath` in a call"}},
         .verdict =
             "the session broke off: the client went away, or sent `exit` without `shutdown`",
         .examples = {"ulsp serve --mcp", "ulsp serve --lsp --no-daemon"}},
        {.verb = "daemon",
         .sub = "status",
         .group = serve_group,
         .summary = "every repository the shared daemon has loaded",
         .flags = {json_flag()},
         .verdict = "no daemon runs (one starts when a client connects)",
         .tool = "status",
         .examples = {"ulsp daemon status"}},
        {.verb = "daemon",
         .sub = "stats",
         .group = serve_group,
         .summary = "the daemon's threads, memory and sessions",
         .flags = {json_flag()},
         .verdict = "no daemon runs",
         .examples = {"ulsp daemon stats"}},
        {.verb = "daemon",
         .sub = "stop",
         .group = serve_group,
         .summary = "ask the daemon to finish what it is answering and exit",
         .flags = {json_flag()},
         .verdict = "no daemon runs",
         .examples = {"ulsp daemon stop"}},
        {.verb = "daemon",
         .sub = "run",
         .group = serve_group,
         .summary = "be the daemon, in the foreground (what `serve` starts)",
         .examples = {"ulsp daemon run"}},
        {.verb = "service",
         .sub = "install",
         .group = serve_group,
         .summary = "write the user units that start the daemon on a connection",
         .details = "systemd on Linux, launchd on macOS. Prints the command that enables them;\n"
                    "ulsp never runs it.",
         .flags = {{.name = "--memory-high",
                    .help = "the unit's memory limit",
                    .type = Value::size,
                    .value = "<size>",
                    .fallback = "4G"},
                   dry_run_flag("print the units, write nothing"),
                   json_flag()},
         .examples = {"ulsp service install --memory-high 2G"}},
        {.verb = "service",
         .sub = "uninstall",
         .group = serve_group,
         .summary = "remove the user units",
         .flags = {dry_run_flag("say what would go, remove nothing"), json_flag()},
         .verdict = "the socket is still enabled: disable it first",
         .examples = {"ulsp service uninstall"}},
        {.verb = "service",
         .sub = "status",
         .group = serve_group,
         .summary = "are the units installed and enabled, is there a socket",
         .flags = {json_flag()},
         .verdict = "the units are not installed",
         .examples = {"ulsp service status"}},
        {.verb = "hook",
         .sub = "pre-tool-use",
         .group = serve_group,
         .summary = "Claude Code's PreToolUse hook on Grep and Glob: names what the index defines",
         .details = "Reads the event on stdin. It never blocks a call: whatever goes wrong is one\n"
                    "line on stderr and exit 0.",
         .examples = {"ulsp hook pre-tool-use"}},
        {.verb = "install",
         .group = setup_group,
         .summary = "register the MCP server with an agent or an editor",
         .details =
             "--client edits that client's own user configuration, and adds a short block to\n"
             "the instructions file of one that has it. --project adds an entry to the\n"
             "repository's .mcp.json, to commit: it starts the ulsp a person has, and\n"
             "fetches it with bunx or npx for one who has none. Again: updates an entry\n"
             "another version of ulsp wrote.",
         .flags = install_flags(),
         .usage = "install --client <name> [--hooks] | --project [--root <dir>]",
         .examples = {"ulsp install --client claude --hooks",
                      "ulsp install --client codex --client zed --dry-run",
                      "ulsp install --project"}},
        {.verb = "uninstall",
         .group = setup_group,
         .summary = "take the MCP server out of a client again",
         .details =
             "Restores a file byte for byte when it is as `install` left it, and removes only\n"
             "ulsp's own entry otherwise.",
         .flags = uninstall_flags(),
         .usage = "uninstall --client <name> | --project [--root <dir>]",
         .examples = {"ulsp uninstall --client claude", "ulsp uninstall --project"}},
        {.verb = "plugin",
         .sub = "install",
         .group = setup_group,
         .summary = "pin a community plugin in ulsp.lock, or fetch what ulsp.lock pins",
         .details =
             "Fetches the repository's archive over HTTPS, validates it and pins its commit\n"
             "and content hash. Without a URL: fetches the pins this machine lacks.",
         .operands = {{.name = "git-url[@ref]", .help = "a tag, branch or commit after @"}},
         .flags = project_flags(),
         .examples = {"ulsp plugin install https://github.com/acme/ulsp-zig@v1.2.0"}},
        {.verb = "plugin",
         .sub = "update",
         .group = setup_group,
         .summary = "move pins to what their tag or branch names now",
         .operands = {plugin_name(false)},
         .flags = project_flags(),
         .examples = {"ulsp plugin update"}},
        {.verb = "plugin",
         .sub = "remove",
         .group = setup_group,
         .summary = "take a plugin out of ulsp.lock",
         .operands = {plugin_name(true)},
         .flags = project_flags(),
         .examples = {"ulsp plugin remove zig"}},
        {.verb = "plugin",
         .sub = "list",
         .group = setup_group,
         .summary = "the pinned plugins, and whether this machine has them",
         .flags = project_flags(),
         .examples = {"ulsp plugin list"}},
        {.verb = "plugin",
         .sub = "check",
         .group = setup_group,
         .summary = "validate a plugin's directory the way the engine loads it",
         .operands = {{.name = "dir",
                       .help = "the directory holding plugin.lua",
                       .required = true}},
         .flags = {json_flag()},
         .verdict = "the plugin is invalid; the answer says what and how to fix it",
         .examples = {"ulsp plugin check ./my-plugin"}},
        {.verb = "update",
         .group = setup_group,
         .summary = "replace this binary with a newer release, verified",
         .details =
             "Downloads from GitHub, checks the signature and the sha256, and keeps the old\n"
             "binary for --rollback. A ulsp that no package manager owns does this by itself:\n"
             "once a day, when a session starts, to the newest release of its major version\n"
             "that is a day old, and again within hours after it failed. --version holds it\n"
             "at that one. Only `update`, `plugin install` and `plugin update` use the network.",
         .flags = {{.name = "--check", .help = "say whether there is a newer release, no more"},
                   dry_run_flag("download and verify, replace nothing"),
                   {.name = "--channel",
                    .help = "where to look; beta has prereleases too",
                    .type = Value::text,
                    .value = "<name>",
                    .fallback = "stable",
                    .choices = {"stable", "beta"}},
                   {.name = "--version",
                    .help = "exactly that release, older ones too",
                    .type = Value::text,
                    .value = "<X.Y.Z>"},
                   {.name = "--rollback", .help = "back to the binary the last update replaced"},
                   {.name = "--auto",
                    .help = "updates by itself (on until you turn it off); run: what a session "
                            "starts",
                    .type = Value::text,
                    .value = "<on|off|run>",
                    .choices = {"on", "off", "run"}},
                   {.name = "--notice",
                    .help = "a line about a newer release after a command you typed, once a day "
                            "(off until you turn it on; for an install something else updates)",
                    .type = Value::text,
                    .value = "<on|off>",
                    .choices = {"on", "off"}},
                   json_flag()},
         .usage =
             "update [--check | --dry-run] [--channel <name> | --version <X.Y.Z>] | --rollback "
             "| --auto <on|off|run> | --notice <on|off>",
         .examples = {"ulsp update --check", "ulsp update", "ulsp update --auto off"}},
        {.verb = "completions",
         .group = setup_group,
         .summary = "print a shell's completion script",
         .operands = {{.name = "shell",
                       .help = "bash, zsh or fish",
                       .required = true,
                       .choices = {"bash", "zsh", "fish"}}},
         .examples = {"ulsp completions bash > ~/.local/share/bash-completion/completions/ulsp"}},
    };
}

} // namespace ulsp::cli::rows
