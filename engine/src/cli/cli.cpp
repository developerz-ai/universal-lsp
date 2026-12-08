#include "engine/cli/cli.hpp"

#include "cli/verbs.hpp"
#include "engine/lsp/index_backend.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/runner/runner.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <iostream>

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

using Handler = Answer (*)(Session&);

struct Verb {
    VerbSpec spec;
    Handler handler;
    /// Which positional names the workspace; nullopt: --root or cwd.
    std::optional<std::size_t> root_operand;
};

const std::array<Verb, 16>& verbs() {
    static const std::array<Verb, 16> table{{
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
          "incoming and outgoing edges of one symbol",
          {json_flag, root_flag},
          1,
          1},
         verb_relations,
         std::nullopt},
        {{"impact",
          "[symbol...] [--diff <file>]",
          "what depends on this, transitively",
          {json_flag, root_flag, diff_flag, depth_flag, limit_flag},
          0},
         verb_impact,
         std::nullopt},
        {{"path",
          "<from> <to>",
          "the shortest dependency path between two symbols, over certain edges",
          {json_flag,
           root_flag,
           {"--allow-heuristic", false,
            "may route through heuristic/candidate edges (fewest of them first)"}},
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
          "[focus...] [--mode repo_map|architecture|file_tree]",
          "the MCP `map` answer: repo map, architecture or file tree",
          {json_flag,
           root_flag,
           {"--mode", true, "repo_map (default), architecture or file_tree"},
           {"--budget", true, "answer size cap in characters"}},
          0},
         verb_map,
         std::nullopt},
        {{"sg",
          "<pattern> --lang <id> [paths...]",
          "the MCP `structural_search` answer: code-shaped search with $X / $$$",
          {json_flag, root_flag, limit_flag, {"--lang", true, "language id: typescript, ..."}},
          1},
         verb_sg,
         std::nullopt},
        {{"cycles", "[path]", "import cycles; exit 1 when there are any", {json_flag}, 0, 1},
         verb_cycles,
         0},
        {{"doctor", "[path]", "one row per thing that can drift", {json_flag}, 0, 1},
         verb_doctor,
         0},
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
           "  ulsp serve --mcp|--lsp --no-daemon\n"
           "      MCP or LSP over stdio, in this process (runner mode)\n" +
           usage_text(specs()).substr(
               std::string_view("usage: ulsp <command> [options]\n\n").size());
}

bool wants_json(std::span<const std::string_view> args) {
    return std::find(args.begin(), args.end(), "--json") != args.end();
}

Exit fail(std::span<const std::string_view> args, const CliEnv& env, Exit exit,
          const std::string& message) {
    env.err << "ulsp: " << message << '\n';
    if (exit == Exit::usage) {
        env.err << "\nusage: ulsp <command> [options]\n\n" << usage();
    }
    if (wants_json(args)) {
        rpc::MutDoc doc;
        const auto obj = doc.object();
        doc.set(obj, "status", doc.string(status_name(exit)));
        doc.set(obj, "summary", doc.string(message));
        doc.set(obj, "data", doc.object());
        doc.set(obj, "next", doc.array());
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
    const auto table = specs();
    auto parsed = parse_args(args, table);
    if (!parsed) {
        return fail(args, env, Exit::usage, parsed.error().what());
    }
    const auto& verb = verbs()[static_cast<std::size_t>(parsed.value().verb - table.data())];
    try {
        auto root_operand = verb.root_operand;
        if (verb.spec.name == "index" &&
            (parsed.value().positional.empty() || parsed.value().positional[0] != "snapshot")) {
            root_operand = 0;
        }
        Session session(parsed.value(), env, root_operand);
        return session.emit(verb.handler(session));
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

int run_main(std::span<const std::string_view> args) {
    if (!args.empty() &&
        (args.front() == "serve" || args.front() == "--version" || args.front() == "-V")) {
        return runner::run_cli(
            args,
            [](const core::Clock& clock) {
                std::error_code ec;
                mcp::CodeToolsOptions options;
                options.host.root = fs::current_path(ec);
                options.host.cache_env = cache::cache_env_from_environment();
                return mcp::code_tools(clock, std::move(options));
            },
            [](const core::Clock& clock) {
                lsp::IndexBackendOptions options;
                options.clock = &clock;
                options.cache_env = cache::cache_env_from_environment();
                return lsp::make_index_backend(std::move(options));
            });
    }
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    const core::SystemClock clock;
    const CliEnv env{cwd,  cache::cache_env_from_environment(), std::cin, std::cout, std::cerr,
                     clock};
    return static_cast<int>(run(args, env));
}

} // namespace ulsp::cli
