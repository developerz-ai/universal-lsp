#include "engine/cli/cli.hpp"

#include "cli/verbs.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/crash/crash.hpp"
#include "engine/version.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <utility>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

const FlagSpec json_flag{"--json", false, "print the {status, summary, data, next} envelope"};
const FlagSpec root_flag{"--root", true, "the workspace (default: the current directory)"};
const FlagSpec no_marker{"--no-marker", false, "do not write <root>/.ulsp/index.json"};
const FlagSpec base_flag{"--base", true,
                         "overlay base: a snapshot or another checkout's cache directory"};
const FlagSpec limit_flag{"--limit", true, "at most this many results"};
const FlagSpec depth_flag{"--depth", true, "at most this many hops"};
const FlagSpec diff_flag{"--diff", true, "a unified diff file (- for stdin) naming the change"};
const FlagSpec heuristic_flag{"--allow-heuristic", false,
                              "also follow heuristic/candidate edges (default: certain only)"};
// Declared so the refusal can say how instead of "unknown flag": reading git
// history means running git, and the engine spawns nothing (ADR 0003).
const FlagSpec git_range_flag{"--git-range", true,
                              "refused: pipe it instead, `git diff A..B | ulsp affected --diff -`"};

using Handler = Answer (*)(Session&);

struct Verb {
    VerbSpec spec;
    Handler handler;
    /// Which positional names the workspace; nullopt: --root or cwd.
    std::optional<std::size_t> root_operand;
};

const std::array<Verb, 27>& verbs() {
    static const std::array<Verb, 27> table{{
        {{"init",
          "[path]",
          "build the index (repairs a broken one); writes .ulsp/index.json",
          {json_flag, no_marker, base_flag},
          0,
          1},
         verb_init,
         0},
        {{"sync",
          "[path]",
          "integrate changes since the last sync; prints `changed N files`",
          {json_flag, no_marker, base_flag},
          0,
          1},
         verb_sync,
         0},
        {{"index",
          "[path] --rebuild | snapshot <dir>",
          "a forced full rebuild, or a consistent copy of the index into <dir>",
          {json_flag, no_marker, root_flag, {"--rebuild", false, "rebuild from source"}},
          0,
          2},
         verb_index,
         std::nullopt},
        {{"status",
          "[path]",
          "is the index usable and fresh?",
          {json_flag, {"--strict", false, "exit 1 unless complete and fresh (CI)"}},
          0,
          1},
         verb_status,
         0},
        {{"settle",
          "[path]",
          "integrate every change on disk now (no daemon: same as sync, "
          "without the marker)",
          {json_flag},
          0,
          1},
         verb_settle,
         0},
        {{"search",
          "<query...>",
          "ranked symbol search: names, qualified names, words",
          {json_flag, root_flag, limit_flag},
          1},
         verb_search,
         std::nullopt},
        {{"symbol",
          "<name|A.b|path:A.b|#handle>",
          "where a symbol is and what it looks like",
          {json_flag, root_flag, limit_flag},
          1,
          1},
         verb_symbol,
         std::nullopt},
        {{"relations",
          "<symbol>",
          "incoming and outgoing edges of one symbol (certain; +K heuristic counted)",
          {json_flag, root_flag, heuristic_flag},
          1,
          1},
         verb_relations,
         std::nullopt},
        {{"impact",
          "[symbol...] [--diff <file>]",
          "what depends on this, transitively, over certain edges",
          {json_flag, root_flag, diff_flag, depth_flag, limit_flag, heuristic_flag, git_range_flag},
          0},
         verb_impact,
         std::nullopt},
        {{"path",
          "<from> <to>",
          "the shortest dependency path between two symbols, over certain edges",
          {json_flag,
           root_flag,
           heuristic_flag,
           {"--k", true, "the MCP `path` answer: this many routes (1-5), best first"}},
          2,
          2},
         verb_path,
         std::nullopt},
        {{"affected",
          "[files...] [--stdin] [--diff <file>]",
          "test files affected by a change, one per line (CI test selection)",
          {json_flag,
           root_flag,
           diff_flag,
           depth_flag,
           limit_flag,
           git_range_flag,
           {"--stdin", false, "read file paths from stdin, one per line"}},
          0},
         verb_affected,
         std::nullopt},
        {{"explore",
          "<query...>",
          "the MCP `explore` answer: blast radius, relationships, source",
          {json_flag,
           root_flag,
           {"--max-files", true, "files with source (default by repo size)"},
           {"--budget", true, "answer size cap in characters"}},
          1},
         verb_explore,
         std::nullopt},
        {{"map",
          "[focus...] [--mode repo_map|architecture|file_tree|unreferenced]",
          "the MCP `map` answer: repo map, architecture, file tree or unreferenced code",
          {json_flag,
           root_flag,
           {"--mode", true, "repo_map (default), architecture, file_tree or unreferenced"},
           {"--budget", true, "answer size cap in characters"}},
          0},
         verb_map,
         std::nullopt},
        {{"sg",
          "<pattern> --lang <id> [paths...] [--rewrite <template> [--dry-run]] | --rules <file>",
          "the MCP `structural_search` answer: code-shaped search with $X / $$$; "
          "--rewrite replaces each match ($X substituted), --rules runs a lint rule file",
          {json_flag,
           root_flag,
           limit_flag,
           {"--lang", true, "language id: typescript, ..."},
           {"--inside", true, "only matches within a match of this pattern"},
           {"--has", true, "only matches with a match of this pattern in them"},
           {"--not-inside", true, "no match within a match of this pattern"},
           {"--not-has", true, "no match with a match of this pattern in it"},
           {"--rewrite", true, "replace each match with this template ($X: the binding)"},
           {"--dry-run", false, "with --rewrite: print the diff, write nothing"},
           {"--rules", true, "a TOML file of [rule.<id>] lang/pattern/message; exit 1 on a match"}},
          0},
         verb_sg,
         std::nullopt},
        {{"trace",
          "[file|-]",
          "the MCP `trace_to_symbols` answer: a stack trace (default: stdin) to definitions",
          {json_flag, root_flag},
          0,
          1},
         verb_trace,
         std::nullopt},
        {{"changes",
          "--since <snapshot dir>",
          "definitions added, removed, or changed in signature or body since a snapshot",
          {json_flag, root_flag, {"--since", true, "a directory from `ulsp index snapshot`"}},
          0,
          0},
         verb_changes,
         std::nullopt},
        {{"cycles", "[path]", "import cycles; exit 1 when there are any", {json_flag}, 0, 1},
         verb_cycles,
         0},
        {{"check-layers",
          "[path]",
          "dependencies that break ulsp.toml [layers.*] rules; exit 1 when there are any",
          {json_flag},
          0,
          1},
         verb_check_layers,
         0},
        {{"check-docs",
          "[path]",
          "Markdown code spans like `Store.fetch` that name no definition; exit 1 when any",
          {json_flag},
          0,
          1},
         verb_check_docs,
         0},
        {{"doctor", "[path]", "one row per thing that can drift", {json_flag}, 0, 1},
         verb_doctor,
         0},
        {{"report",
          "",
          "a file for a bug report (crashes, logs, counts; no source, no names) and the address "
          "of the issue form",
          {json_flag,
           root_flag,
           {"--out", true, "the file to write (default: ulsp-report-<time>.md here)"},
           {"--include-paths", false, "also log messages and paths, which can name your files"}},
          0,
          0},
         verb_report,
         std::nullopt},
        {{"bench",
          "[path]",
          "cold index, warm open, no-op sync and answer latency, in a throwaway cache",
          {json_flag, {"--runs", true, "answer repetitions for the medians (default 5)"}},
          0,
          1},
         verb_bench,
         0},
        {{"export",
          "--jsonl|--graphml|--scip|--sqlite <file|->",
          "the graph for other tools: JSON lines, GraphML, a SCIP index, or SQLite",
          {json_flag,
           root_flag,
           {"--jsonl", false, "one JSON object per node and edge"},
           {"--graphml", false, "GraphML 1.0 (yEd, Gephi, NetworkX)"},
           {"--scip", false, "a SCIP index (Sourcegraph)"},
           {"--sqlite", false, "a SQLite database for ad-hoc SQL (an export, never read back)"}},
          1,
          1},
         verb_export,
         std::nullopt},
        {{"import",
          "--scip <file|->",
          "measure the graph against a precise SCIP index: proven, guessed, missing",
          {json_flag, root_flag, {"--scip", true, "the SCIP index (- for stdin)"}},
          0,
          0},
         verb_import,
         std::nullopt},
        {{"ingest-cochange",
          "[file|-]",
          "store which files change together, from "
          "`git log --format=tformat:%x00%H --name-only` piped in",
          {json_flag, root_flag},
          0,
          1},
         verb_ingest_cochange,
         std::nullopt},
        {{"ingest-blame",
          "<blamed file> [porcelain file|-]",
          "store who last changed each definition of a file, from `git blame --line-porcelain`",
          {json_flag, root_flag},
          1,
          2},
         verb_ingest_blame,
         std::nullopt},
        {{"ingest-profile",
          "[file|-]",
          "store samples per definition from a folded-stack profile (`a;b;c 42`)",
          {json_flag, root_flag},
          0,
          1},
         verb_ingest_profile,
         std::nullopt},
    }};
    return table;
}

std::vector<VerbSpec> specs() {
    std::vector<VerbSpec> out;
    for (const Verb& v : verbs()) {
        out.push_back(v.spec);
    }
    return out;
}

std::string usage() {
    return "  ulsp --version\n      print the version (X.Y.Z)\n"
           "  ulsp serve --mcp|--lsp [--no-daemon]\n"
           "      MCP or LSP over stdio: through the shared per-user daemon, or with\n"
           "      --no-daemon in this process (runner mode)\n"
           "  ulsp daemon status|stop\n"
           "      every workspace the daemon serves; ask it to drain and exit\n"
           "  ulsp cache ls|prune [--older-than <dur>] [--dry-run] [--json]\n"
           "      every workspace cache / delete the unused ones (ULSP_CACHE_TTL, default 7d)\n"
           "  ulsp install --client <name> [--hooks] [--dry-run]\n"
           "      register ulsp's MCP server with an agent or editor (--hooks: Claude Code's\n"
           "      fail-open Grep/Glob hook too)\n"
           "  ulsp uninstall --client <name> [--dry-run]\n"
           "      take it out again, each file restored byte for byte\n"
           "  ulsp hook pre-tool-use\n"
           "      Claude Code PreToolUse hook on Grep/Glob: names the indexed definitions;\n"
           "      never blocks (packaging/agents/claude-code)\n" +
           usage_text(specs()).substr(
               std::string_view("usage: ulsp <command> [options]\n\n").size());
}

bool wants_json(std::span<const std::string_view> args) {
    return std::find(args.begin(), args.end(), "--json") != args.end();
}

Exit fail(std::span<const std::string_view> args, const CliEnv& env, Exit exit,
          const std::string& message) {
    env.err << "ulsp: " << message << '\n';
    if (exit == Exit::internal) {
        env.err
            << "if this looks like a bug in ulsp, `ulsp report` packs the details for an issue\n";
    }
    if (exit == Exit::usage) {
        env.err << "\nusage: ulsp <command> [options]\n\n" << usage();
    }
    if (wants_json(args)) {
        rpc::MutDoc doc;
        const auto obj = doc.object();
        doc.set(obj, "status", doc.string(status_name(exit)));
        doc.set(obj, "summary", doc.string(message));
        doc.set(obj, "data", doc.object());
        const auto next = doc.array();
        if (exit == Exit::internal) {
            doc.push(next, doc.string("ulsp report"));
        }
        doc.set(obj, "next", next);
        env.out << doc.write(obj) << '\n';
    }
    return exit;
}

} // namespace

Exit run(std::span<const std::string_view> args, const CliEnv& env) {
    if (!args.empty() &&
        (args.front() == "--help" || args.front() == "-h" || args.front() == "help")) {
        env.out << "usage: ulsp <command> [options]\n\n" << usage();
        return Exit::ok;
    }
    if (!args.empty() && args.front() == "hook") {
        crash::set_process("cli", "hook");
        return run_hook(args.subspan(1), env);
    }
    std::chrono::seconds ttl{};
    try {
        ttl = cache::cache_ttl_from_env(std::getenv("ULSP_CACHE_TTL"));
    } catch (const core::ConfigError& e) {
        return fail(args, env, Exit::usage, e.what());
    }
    if (!args.empty() && args.front() == "cache") {
        crash::set_process("cli", "cache");
        try {
            return run_cache(args.subspan(1), env, ttl);
        } catch (const UsageError& e) {
            return fail(args, env, Exit::usage, e.what());
        } catch (const core::ConfigError& e) {
            return fail(args, env, Exit::usage, e.what());
        } catch (const std::exception& e) {
            return fail(args, env, Exit::internal, e.what());
        }
    }
    const auto table = specs();
    auto parsed = parse_args(args, table);
    if (!parsed) {
        return fail(args, env, Exit::usage, parsed.error().what());
    }
    const auto& verb = verbs()[static_cast<std::size_t>(parsed.value().verb - table.data())];
    if (parsed.value().has("--git-range")) {
        return fail(args, env, Exit::usage,
                    "--git-range would run git, and ulsp spawns no process (ADR 0003) (pipe the "
                    "diff instead: `git diff A..B | ulsp " +
                        std::string(verb.spec.name) + " --diff -`, with your range for A..B)");
    }
    crash::set_process("cli", verb.spec.name);
    try {
        auto root_operand = verb.root_operand;
        if (verb.spec.name == "index" &&
            (parsed.value().positional.empty() || parsed.value().positional[0] != "snapshot")) {
            root_operand = 0;
        }
        Exit exit = Exit::ok;
        {
            Session session(parsed.value(), env, root_operand);
            exit = session.emit(verb.handler(session));
        } // closed first: the session's own cache is stamped as used before the sweep
        sweep_when_due(env, ttl);
        return exit;
    } catch (const UsageError& e) {
        return fail(args, env, Exit::usage, e.what());
    } catch (const VerbFailure& e) {
        return fail(args, env, e.exit(), e.problem() + " (" + e.fix() + ")");
    } catch (const core::ConfigError& e) {
        // A broken ulsp.toml / .git file / cache directory: this root cannot be indexed as is.
        return fail(args, env, Exit::unusable, e.what());
    } catch (const std::exception& e) {
        return fail(args, env, Exit::internal, e.what());
    }
}

int run_main(std::span<const std::string_view> args, AskDaemon ask_daemon) {
    if (args.size() == 1 && (args.front() == "--version" || args.front() == "-V")) {
        std::cout << version_string() << '\n';
        return 0;
    }
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    const core::SystemClock clock;
    const CliEnv env{cwd,
                     cache::cache_env_from_environment(),
                     std::cin,
                     std::cout,
                     std::cerr,
                     clock,
                     std::move(ask_daemon)};
    return static_cast<int>(run(args, env));
}

} // namespace ulsp::cli
