#include "engine/install/clients.hpp"

#include <array>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

constexpr std::array<std::string_view, 6> kClients{"claude",   "codex", "cursor",
                                                   "opencode", "zed",   "vscode"};

constexpr std::string_view kInstructions =
    "## ulsp: code graph (MCP)\n"
    "\n"
    "The `ulsp` MCP server answers code questions from a resolved symbol graph. Call its\n"
    "`explore` tool before a grep/read loop: one call returns the relevant symbols' source\n"
    "and the call paths between them. Use it for \"where is X\", \"what calls X\" and\n"
    "\"what breaks if I change X\".\n";

std::string toml_string(std::string_view text) {
    // TOML basic strings share JSON's escapes for everything a path can hold.
    return json_quote(text);
}

std::string toml_array(const std::vector<std::string>& items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        out += (i == 0 ? "" : ", ") + toml_string(items[i]);
    }
    return out + "]";
}

FileEdit json_edit(fs::path file, std::vector<std::string> path, FlatObject value) {
    return {std::move(file), JsonEdit{std::move(path), "ulsp", std::move(value)}};
}

FileEdit instructions_edit(fs::path file, std::string_view client) {
    return {std::move(file), BlockEdit{markdown_markers(client), std::string(kInstructions), {}}};
}

/// `~/.config/<app>` on Linux, macOS's Application Support for apps that use
/// it, `%APPDATA%\<app>` on Windows.
fs::path app_config(const Environment& env, std::string_view windows_name,
                    std::string_view mac_support_name, std::string_view xdg_name) {
    switch (env.platform) {
    case Platform::windows:
        return env.appdata / windows_name;
    case Platform::macos:
        if (!mac_support_name.empty()) {
            return env.home / "Library" / "Application Support" / mac_support_name;
        }
        return env.config / xdg_name;
    case Platform::linux_like:
        return env.config / xdg_name;
    }
    return env.config / xdg_name;
}

/// POSIX shell quoting, only when needed: Claude Code runs the hook through a shell.
std::string shell_word(std::string_view word) {
    constexpr std::string_view safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                      "0123456789/._-@+:=,";
    if (!word.empty() && word.find_first_not_of(safe) == std::string_view::npos) {
        return std::string(word);
    }
    std::string out = "'";
    for (const char c : word) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

} // namespace

std::string hook_command(const LaunchCommand& launch) {
    std::string out = shell_word(launch.command);
    for (const std::string& arg : launch.args) {
        if (arg == "serve") {
            break;
        }
        out += " " + shell_word(arg);
    }
    return out + " hook pre-tool-use";
}

std::vector<std::string_view> client_names() {
    return {kClients.begin(), kClients.end()};
}

std::string_view instructions() {
    return kInstructions;
}

core::Result<ClientPlan> plan_client(std::string_view client, const Environment& env,
                                     const LaunchCommand& launch, bool hooks) {
    ClientPlan plan{std::string(client), {}, {}};
    if (hooks && client != "claude") {
        return core::fail(core::ConfigError("ulsp install",
                                            "--hooks is for Claude Code only, not '" +
                                                std::string(client) + "'",
                                            "drop --hooks, or use --client claude"));
    }
    const Field command{"command", launch.command};
    const Field args{"args", launch.args};
    if (client == "claude") {
        // User scope: every project sees it. Claude Code rewrites this file often;
        // uninstall then removes just the entry.
        plan.edits.push_back(json_edit(env.home / ".claude.json", {"mcpServers"},
                                       {{"type", std::string("stdio")}, command, args}));
        plan.edits.push_back(instructions_edit(env.home / ".claude" / "CLAUDE.md", client));
        plan.next_steps = "restart Claude Code; `claude mcp list` should show ulsp";
        if (hooks) {
            // Fail-open: the hook never blocks a Grep/Glob; the timeout (s) is a backstop.
            const std::string entry =
                "[{\"matcher\": \"Grep|Glob\", \"hooks\": [{\"type\": \"command\", "
                "\"command\": " +
                json_quote(hook_command(launch)) + ", \"timeout\": 2}]}]";
            plan.edits.push_back({env.home / ".claude" / "settings.json",
                                  JsonEdit{{"hooks"}, "PreToolUse", RawJson{entry}}});
            plan.next_steps += "; the Grep/Glob hook runs from the next session (`/hooks` lists it)";
        }
    } else if (client == "codex") {
        std::string body = "[mcp_servers.ulsp]\ncommand = " + toml_string(launch.command) +
                           "\nargs = " + toml_array(launch.args) + "\n";
        plan.edits.push_back(
            {env.codex_home / "config.toml",
             BlockEdit{toml_markers(client), std::move(body), "[mcp_servers.ulsp]"}});
        plan.edits.push_back(instructions_edit(env.codex_home / "AGENTS.md", client));
        plan.next_steps = "restart Codex; `/mcp` should list ulsp";
    } else if (client == "cursor") {
        plan.edits.push_back(
            json_edit(env.home / ".cursor" / "mcp.json", {"mcpServers"}, {command, args}));
        plan.next_steps = "restart Cursor and enable ulsp under Settings > MCP. Cursor has no "
                          "global instructions file: add a User Rule telling the agent to call "
                          "ulsp's `explore` before grepping";
    } else if (client == "opencode") {
        std::vector<std::string> argv{launch.command};
        argv.insert(argv.end(), launch.args.begin(), launch.args.end());
        const fs::path dir = app_config(env, "opencode", "", "opencode");
        plan.edits.push_back(
            json_edit(dir / "opencode.json", {"mcp"},
                      {{"type", std::string("local")}, {"command", argv}, {"enabled", true}}));
        plan.edits.push_back(instructions_edit(dir / "AGENTS.md", client));
        plan.next_steps = "restart opencode";
    } else if (client == "zed") {
        const fs::path dir = app_config(env, "Zed", "", "zed");
        plan.edits.push_back(json_edit(dir / "settings.json", {"context_servers"},
                                       {{"source", std::string("custom")}, command, args}));
        plan.next_steps = "Zed reloads settings.json itself; check the Agent panel's server list";
    } else if (client == "vscode") {
        const fs::path dir = app_config(env, "Code", "Code", "Code") / "User";
        plan.edits.push_back(json_edit(dir / "mcp.json", {"servers"},
                                       {{"type", std::string("stdio")}, command, args}));
        plan.next_steps = "run `MCP: List Servers` in VS Code and start ulsp";
    } else {
        std::string known;
        for (const std::string_view name : kClients) {
            known += (known.empty() ? "" : ", ") + std::string(name);
        }
        return core::fail(core::ConfigError("ulsp install",
                                            "unknown client '" + std::string(client) + "'",
                                            "use one of: " + known));
    }
    return plan;
}

} // namespace ulsp::install
