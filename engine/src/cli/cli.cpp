#include "engine/cli/cli.hpp"

#include "cli/help.hpp"
#include "cli/verbs.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/stdio.hpp"
#include "engine/crash/crash.hpp"
#include "engine/version.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <utility>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

using WorkspaceHandler = Answer (*)(Session&);

/// The commands that answer about one repository, by name.
const std::map<std::string_view, WorkspaceHandler>& workspace_handlers() {
    static const std::map<std::string_view, WorkspaceHandler> table{
        {"affected", verb_affected},
        {"bench", verb_bench},
        {"changes", verb_changes},
        {"check-docs", verb_check_docs},
        {"check-layers", verb_check_layers},
        {"cycles", verb_cycles},
        {"doctor", verb_doctor},
        {"explore", verb_explore},
        {"export", verb_export},
        {"impact", verb_impact},
        {"import", verb_import},
        {"index", verb_rebuild},
        {"index snapshot", verb_snapshot},
        {"ingest-blame", verb_ingest_blame},
        {"ingest-cochange", verb_ingest_cochange},
        {"ingest-profile", verb_ingest_profile},
        {"init", verb_init},
        {"map", verb_map},
        {"path", verb_path},
        {"relations", verb_relations},
        {"report", verb_report},
        {"search", verb_search},
        {"settle", verb_settle},
        {"sg", verb_sg},
        {"status", verb_status},
        {"symbol", verb_symbol},
        {"sync", verb_sync},
        {"trace", verb_trace},
    };
    return table;
}

/// `--json` as given, also on a command line that does not parse.
bool wants_json(std::span<const std::string_view> args) {
    const auto end = std::ranges::find(args, "--");
    return std::find(args.begin(), end, "--json") != end;
}

Exit fail(const CliEnv& env, bool json, Exit exit, const std::string& message,
          std::vector<std::string> next = {}, const VerbFailure::Details& details = {}) {
    env.err << "ulsp: " << message << '\n' << details.text;
    Answer answer;
    answer.exit = exit;
    answer.summary = message;
    answer.next = std::move(next);
    if (exit == Exit::internal) {
        env.err
            << "if this looks like a bug in ulsp, `ulsp report` packs the details for an issue\n";
        answer.next.emplace_back("ulsp report");
    }
    if (json) {
        rpc::MutDoc doc;
        const auto data = doc.object();
        if (details.fill) {
            details.fill(doc, data);
        }
        env.out << envelope(doc, answer, data);
    }
    return exit;
}

Exit fail_usage(const CliEnv& env, bool json, const UsageError& e, const Command* command) {
    const Exit exit = fail(env, json, Exit::usage, e.problem() + " (" + e.fix() + ")");
    env.err << (command == nullptr ? std::string("usage: ulsp <command> [options]")
                                   : usage_line(*command))
            << '\n';
    return exit;
}

Exit print(const CliEnv& env, bool json, const Answer& answer, rpc::MutDoc& doc, rpc::MutVal data) {
    if (json) {
        env.out << envelope(doc, answer, data);
    } else {
        env.out << (answer.text.empty() && !answer.raw ? answer.summary + "\n" : answer.text);
    }
    return answer.exit;
}

Exit print_help(const Parsed& parsed, const CliEnv& env, bool json) {
    if (!json) {
        env.out << help_text(parsed.topic);
        return Exit::ok;
    }
    rpc::MutDoc doc;
    const auto data = doc.object();
    help_data(doc, data, parsed.topic);
    Answer answer;
    answer.summary = parsed.topic.empty() ? "every command" : parsed.topic;
    return print(env, json, answer, doc, data);
}

/// `command()`'s answer about one repository. What the command line names is checked where it is
/// read (`named_input`); any other error with an exit code of its own gets it here (exit_of).
template <class F>
Answer in_repository(F&& command) {
    try {
        return command();
    } catch (const UsageError&) {
        throw;
    } catch (const VerbFailure&) {
        throw;
    } catch (const core::Error& e) {
        const Exit exit = exit_of(e);
        if (exit == Exit::internal) {
            throw;
        }
        throw VerbFailure(exit, e.problem(), e.fix());
    }
}

Exit dispatch(const Parsed& parsed, const CliEnv& env, bool json) {
    const Command& command = *parsed.command;
    crash::set_process("cli", command.verb);
    std::chrono::seconds ttl{}; // zero: never by age
    try {
        ttl = cache::cache_ttl_from_env(std::getenv("ULSP_CACHE_TTL"));
    } catch (const core::ConfigError& e) {
        if (command.verb != "doctor") { // it has a row for that
            throw VerbFailure(Exit::usage, e.problem(), e.fix());
        }
    }
    const auto& here = workspace_handlers();
    if (const auto it = here.find(command.name()); it != here.end()) {
        Exit exit = Exit::ok;
        {
            Session session(parsed, env); // what is wrong up to here, the caller gave
            exit = session.emit(in_repository([&] { return it->second(session); }));
        } // the session is closed: its own cache is stamped as used before the sweep
        sweep_when_due(env, ttl);
        return exit;
    }
    rpc::MutDoc doc;
    Output out{json ? env.err : env.out, doc, doc.object()};
    if (command.verb == "cache") {
        return print(env, json, run_cache(parsed, env, ttl, out), doc, out.data);
    }
    if (command.verb == "completions") {
        Answer script;
        script.text = completions(parsed.positional.front());
        return print(env, json, script, doc, out.data);
    }
    const auto& outer = env.outside.handlers;
    const auto it = outer.find(command.verb);
    if (it == outer.end()) {
        throw UsageError("this program cannot `" + command.name() + "`",
                         "run `ulsp " + command.name() + "`", &command);
    }
    return print(env, json, it->second(parsed, out), doc, out.data);
}

/// `exit` of a command that failed; under what kept `serve` from starting, what it is: its client
/// shows that to somebody whose repository started it, and who may never have heard of ulsp.
Exit introduced(const CliEnv& env, const Command* command, Exit exit) {
    if (command != nullptr && command->verb == "serve") {
        env.err << "ulsp is the code index that agents and editors ask "
                   "(https://github.com/developerz-ai/universal-lsp); `ulsp doctor` names what "
                   "keeps it from starting, and the fix\n";
    }
    return exit;
}

/// Parses and answers `args`; what goes wrong is printed, and is the exit code.
Exit answer(std::span<const std::string_view> args, const CliEnv& env) {
    const bool json = wants_json(args);
    const Command* command = nullptr;
    try {
        if (!args.empty() && (args.front() == "--version" || args.front() == "-V")) {
            if (args.size() > 1) {
                throw UsageError("--version takes nothing after it", "run `ulsp --version`");
            }
            env.out << version_string() << '\n';
            return Exit::ok;
        }
        const Parsed parsed = parse(args);
        command = parsed.command;
        return parsed.help ? print_help(parsed, env, json) : dispatch(parsed, env, json);
    } catch (const UsageError& e) {
        return fail_usage(env, json, e, e.command() == nullptr ? command : e.command());
    } catch (const VerbFailure& e) {
        return introduced(
            env, command,
            fail(env, json, e.exit(), e.problem() + " (" + e.fix() + ")", e.next(), e.details()));
    } catch (const core::Error& e) { // by code: a Result rethrows its error as the base
        return introduced(env, command,
                          e.code() == core::ErrorCode::config
                              ? fail(env, json, Exit::usage, e.problem() + " (" + e.fix() + ")")
                              : fail(env, json, Exit::internal, e.what()));
    } catch (const std::exception& e) {
        return introduced(env, command, fail(env, json, Exit::internal, e.what()));
    }
}

} // namespace

Exit exit_of(const core::Error& error) {
    if (const auto* failure = dynamic_cast<const VerbFailure*>(&error)) {
        return failure->exit();
    }
    if (dynamic_cast<const UsageError*>(&error) != nullptr ||
        dynamic_cast<const core::FileExists*>(&error) != nullptr) { // an export's destination
        return Exit::usage;
    }
    switch (error.code()) {
    case core::ErrorCode::config:
    case core::ErrorCode::plugin:    // what ulsp.lock pins is not installed
    case core::ErrorCode::integrity: // or not what was pinned
        return Exit::unusable;
    case core::ErrorCode::invariant:
    case core::ErrorCode::protocol:
    case core::ErrorCode::io:
    case core::ErrorCode::budget_exceeded:
    case core::ErrorCode::cancelled:
        return Exit::internal;
    }
    return Exit::internal;
}

std::optional<TwoEntries> two_entries(const ClientSetup& client, const ProjectEntry& project) {
    if (client.starts.empty() || project.starts.empty() || client.starts == project.starts) {
        return std::nullopt;
    }
    return TwoEntries{"Claude Code has two ulsp entries here, in " + client.file.string() +
                          " and in " + project.file.string() +
                          ": it uses one, and `claude mcp list` warns of conflicting scopes",
                      "keep the one in .mcp.json, which everyone who works here has; keep yours "
                      "too, and ignore the warning, if you open repositories without one: else "
                      "`ulsp uninstall --client " +
                          client.client + "` takes it out"};
}

bool has_handler(const Command& command) {
    return workspace_handlers().contains(command.name()) || command.verb == "cache" ||
           command.verb == "completions" || command.verb == "help" || command.verb == "hook";
}

Exit run(std::span<const std::string_view> args, const CliEnv& env) {
    if (!args.empty() && args.front() == "hook") {
        crash::set_process("cli", "hook");
        return run_hook(args, env);
    }
    const Exit exit = answer(args, env);
    if (!env.out.flush()) { // `ulsp affected > tests.txt` on a full disk must not read as "none"
        env.err << "ulsp: the answer could not be written to stdout (check where it goes: a full "
                   "disk, a closed pipe)\n";
        return Exit::internal;
    }
    return exit;
}

int run_main(std::span<const std::string_view> args, Outside outside) {
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    const core::SystemClock clock;
    const CliEnv env{cwd,
                     cache::cache_env_from_environment(),
                     std::cin,
                     std::cout,
                     std::cerr,
                     clock,
                     std::move(outside),
                     workspace::GitEnv::from_environment(),
                     core::stderr_is_terminal()};
    return static_cast<int>(run(args, env));
}

} // namespace ulsp::cli
