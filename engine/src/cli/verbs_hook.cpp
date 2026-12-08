// `ulsp hook pre-tool-use`: a Claude Code PreToolUse hook on Grep / Glob
// (plan 101 slice 21, fail-open hooks; packaging/agents/claude-code/). Reads
// the hook event on stdin; when the pattern names symbols the workspace index
// defines, prints them and the one `explore` call that answers with their
// source, as non-blocking `additionalContext`.
//
// Fail open, always: any problem is one stderr line and exit 0 with no
// stdout, so the agent's tool call proceeds untouched. Never exit 2 — Claude
// Code reads exit 2 from a PreToolUse hook as "block this call". Answers come
// from the last checkpoint without a disk walk: a hint rides along with every
// Grep, so it must cost less than the read it saves (target p99 300 ms).
#include "cli/hook_hint.hpp"
#include "cli/verbs.hpp"
#include "engine/cache/overlay.hpp"
#include "engine/index/queries.hpp"

#include <exception>
#include <istream>
#include <system_error>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t symbols_per_word = 3;
/// Claude Code's events are a few KiB; anything near this is not one.
constexpr std::size_t max_event_bytes = std::size_t{1} << 20;

/// The nearest directory at or above `dir` with an index (its own, or a
/// worktree's base); nullopt when there is none.
std::optional<fs::path> indexed_root(const fs::path& dir, const cache::CacheEnv& cache) {
    std::error_code ec;
    for (fs::path at = fs::weakly_canonical(dir, ec); !ec && !at.empty(); at = at.parent_path()) {
        if (fs::exists(cache::cache_dir_for(at, cache) / cache::index_file, ec) ||
            cache::default_base_dir(at, cache)) {
            return at;
        }
        if (at == at.root_path()) {
            break;
        }
    }
    return std::nullopt;
}

std::string optional_string(const rpc::JsonValue& v) {
    return v.present() && !v.is_null() ? std::string(v.as_string()) : std::string();
}

/// The hint JSON for one event, or "" when there is nothing to say.
std::string pre_tool_use(const std::string& input, const CliEnv& env) {
    const auto doc = rpc::JsonDoc::parse(input);
    const auto root = doc.root();
    const std::string tool = optional_string(root.field("tool_name"));
    if (tool != "Grep" && tool != "Glob") {
        return {};
    }
    const auto tool_input = root.field("tool_input");
    if (!tool_input.present()) {
        return {};
    }
    const auto words = pattern_identifiers(optional_string(tool_input.field("pattern")),
                                           tool == "Grep" ? PatternKind::regex : PatternKind::glob);
    if (words.empty()) {
        return {};
    }
    // Where the search runs: the tool's own `path` (relative to the event's
    // cwd), else that cwd — another checkout has another index.
    const std::string cwd = optional_string(root.field("cwd"));
    const fs::path base = cwd.empty() ? env.cwd : fs::path(cwd);
    const std::string path = optional_string(tool_input.field("path"));
    const fs::path at = path.empty() ? base : base / path; // an absolute path replaces base
    const auto workspace = indexed_root(at, env.cache);
    if (!workspace) {
        return {};
    }
    const Parsed none;
    const CliEnv at_root{*workspace, env.cache, env.in, env.out, env.err, env.clock};
    Session session(none, at_root, std::nullopt);
    const auto snap = session.open_warm().snapshot();
    std::vector<HintMatch> matches;
    for (const auto& word : words) {
        const auto rows = indexer::resolve_symbol(*snap, word);
        HintMatch m{word, {}, rows.size()};
        for (std::size_t i = 0; i < rows.size() && i < symbols_per_word; ++i) {
            const auto v = indexer::view(*snap, snap->row_node(rows[i]));
            m.symbols.push_back({v.kind, v.name, v.path + ":" + std::to_string(v.line),
                                 indexer::symbol_handle(*snap, rows[i])});
        }
        matches.push_back(std::move(m));
    }
    // A bare `ulsp explore` runs at the shell's cwd: name the root when that is not it.
    std::error_code ec;
    const bool from_root = fs::weakly_canonical(base, ec) == *workspace;
    const std::string text = hint_text(matches, from_root ? std::string() : workspace->string());
    return text.empty() ? std::string() : hook_output(text);
}

} // namespace

Exit run_hook(std::span<const std::string_view> args, const CliEnv& env) {
    try {
        if (args.size() != 1 || args.front() != "pre-tool-use") {
            env.err << "ulsp hook: expected `ulsp hook pre-tool-use` (Claude Code PreToolUse "
                       "event on stdin); the tool call proceeds without a hint\n";
            return Exit::ok;
        }
        std::string input(max_event_bytes + 1, '\0');
        env.in.read(input.data(), static_cast<std::streamsize>(input.size()));
        input.resize(static_cast<std::size_t>(env.in.gcount()));
        if (input.size() > max_event_bytes) {
            env.err << "ulsp hook: the event on stdin is over " << max_event_bytes
                    << " bytes, not a hook event; the tool call proceeds without a hint\n";
            return Exit::ok;
        }
        env.out << pre_tool_use(input, env);
    } catch (const std::exception& e) {
        env.err << "ulsp hook: " << e.what() << " (the tool call proceeds without a hint)\n";
    }
    return Exit::ok;
}

} // namespace ulsp::cli
