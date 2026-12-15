#include "engine/install/plugin_command.hpp"

#include "analysis/grammars.hpp"
#include "engine/cache/location.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/update/http.hpp"
#include "engine/version.h"

#include <iostream>
#include <system_error>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

core::ConfigError bad_usage(const std::string& problem) {
    return core::ConfigError("ulsp plugin", problem, "run `ulsp plugin --help`");
}

constexpr std::string_view usage =
    "usage: ulsp plugin install [<git-url>[@<ref>]] [--root <dir>]\n"
    "       ulsp plugin update [<name>] [--root <dir>]\n"
    "       ulsp plugin remove <name> [--root <dir>]\n"
    "       ulsp plugin list [--root <dir>]\n"
    "       ulsp plugin check <dir>\n"
    "\n"
    "Community plugins, pinned in the project's ulsp.lock (check it in).\n"
    "install <git-url>[@<ref>] fetches the repository's archive of a tag, branch or\n"
    "commit (default: the default branch) over HTTPS, validates the plugin, and pins\n"
    "its commit and content hash. install with no URL fetches whatever ulsp.lock pins\n"
    "and this machine lacks, and refuses bytes that do not match the pinned hash.\n"
    "update resolves the pinned refs again. Only install and update use the network;\n"
    "`ulsp serve` never does. --root names the project (default: the current directory).\n"
    "check validates a plugin directory the way the daemon loads it.\n";

std::string checked(const fs::path& dir, const plugin::LoadOptions& options) {
    const plugin::CheckReport report = plugin::check_plugin_dir(dir, options);
    std::string out = "ok: " + report.name + " " + report.version + "\n  languages:";
    for (const std::string& language : report.languages) {
        out += " " + language;
    }
    out += "\n  queries:";
    for (const std::string_view query : report.queries) {
        out += " " + std::string(query);
    }
    return out + "\n  callbacks: " + std::to_string(report.callbacks) + "\n";
}

} // namespace

PluginCommand parse_plugin_command(std::span<const std::string_view> args) {
    PluginCommand command;
    std::optional<std::string_view> verb;
    std::optional<std::string_view> argument;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--help" || args[i] == "-h") {
            return {};
        }
        if (args[i] == "--root") {
            if (i + 1 == args.size()) {
                throw bad_usage("--root needs a directory");
            }
            command.root = fs::path(args[++i]);
        } else if (args[i].starts_with('-')) {
            throw bad_usage("unknown option '" + std::string(args[i]) + "'");
        } else if (!verb) {
            verb = args[i];
        } else if (!argument) {
            argument = args[i];
        } else {
            throw bad_usage("unexpected argument '" + std::string(args[i]) + "'");
        }
    }
    if (!verb) {
        return command;
    }
    using Verb = PluginCommand::Verb;

    struct Row {
        std::string_view word;
        Verb verb;
        bool needs_argument;
        bool takes_argument;
    };

    for (const Row& row :
         {Row{"install", Verb::install, false, true}, Row{"update", Verb::update, false, true},
          Row{"remove", Verb::remove, true, true}, Row{"list", Verb::list, false, false},
          Row{"check", Verb::check, true, true}}) {
        if (row.word != *verb) {
            continue;
        }
        if (row.needs_argument && !argument) {
            throw bad_usage("`plugin " + std::string(row.word) + "` needs an argument");
        }
        if (!row.takes_argument && argument) {
            throw bad_usage("`plugin " + std::string(row.word) + "` takes no argument, got '" +
                            std::string(*argument) + "'");
        }
        command.verb = row.verb;
        command.argument = std::string(argument.value_or(""));
        return command;
    }
    throw bad_usage("unknown plugin command '" + std::string(*verb) + "'");
}

std::string run_plugin(const PluginCommand& command, const PluginEnv& env) {
    switch (command.verb) {
    case PluginCommand::Verb::help:
        return std::string(usage);
    case PluginCommand::Verb::install:
        return command.argument.empty()
                   ? restore_plugins(env)
                   : install_plugin(env, parse_plugin_source(command.argument));
    case PluginCommand::Verb::update:
        return update_plugins(env, command.argument);
    case PluginCommand::Verb::remove:
        return remove_plugin(env, command.argument);
    case PluginCommand::Verb::list:
        return list_plugins(env);
    case PluginCommand::Verb::check:
        return checked(command.argument, env.options);
    }
    throw core::InvariantError("install::run_plugin", "a verb outside the enum",
                               "parse_plugin_command builds every PluginCommand");
}

Fetch http_fetch() {
    return [](const std::string& url) -> core::Result<std::string> {
        update::HttpOptions options;
        options.max_body = max_tree_bytes;
        options.headers.emplace_back("User-Agent", std::string("ulsp/") + ULSP_VERSION_STRING);
        core::Result<update::HttpResponse> response = update::http_get(url, options);
        if (!response) {
            return core::fail(core::IoError("install::http_fetch", response.error().problem(),
                                            response.error().fix()));
        }
        if (response.value().status != 200) {
            return core::fail(core::IoError(
                "install::http_fetch", "HTTP " + std::to_string(response.value().status),
                "check the repository URL and the ref; a private repository, or a forge that "
                "serves no archive at this path, is not supported "
                "(docs/plugins/distribution.md)"));
        }
        return std::move(response.value().body);
    };
}

std::optional<int> run_plugin_command(std::span<const std::string_view> args) {
    if (args.empty() || args.front() != "plugin") {
        return std::nullopt;
    }
    try {
        const PluginCommand command = parse_plugin_command(args);
        PluginEnv env;
        if (command.verb != PluginCommand::Verb::help) {
            std::error_code ec;
            env.root = command.root.value_or(fs::current_path(ec));
            if (!fs::is_directory(env.root, ec)) {
                throw bad_usage("the project root '" + env.root.generic_string() +
                                "' is not a directory");
            }
            env.store = cache::cache_base(cache::cache_env_from_environment()) / "plugins";
            env.fetch = http_fetch();
            for (const analysis::Grammar& grammar : analysis::grammars()) {
                env.options.official_grammars.emplace_back(grammar.id);
            }
        }
        std::cout << run_plugin(command, env);
        return 0;
    } catch (const core::Error& e) {
        std::cerr << "ulsp: " << e.what() << '\n';
        return e.code() == core::ErrorCode::config ? 2 : 1;
    } catch (const fs::filesystem_error& e) {
        std::cerr << "ulsp: io error at ulsp plugin: " << e.what()
                  << " (fix: check the permissions of the project root and the plugin store)\n";
        return 1;
    }
}

} // namespace ulsp::install
