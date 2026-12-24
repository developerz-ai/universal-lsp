// `ulsp hook pre-tool-use`: a Claude Code PreToolUse hook on Grep / Glob
// (plan 101 slice 21, fail-open hooks; packaging/agents/claude-code/). Reads
// the hook event on stdin; when the pattern names symbols the workspace index
// defines, prints them and the one `explore` call that answers with their
// source, as non-blocking `additionalContext`.
//
// Fail open, always: any problem is one stderr line and exit 0 with no
// stdout, so the agent's tool call proceeds untouched. Never exit 2 — Claude
// Code reads exit 2 from a PreToolUse hook as "block this call". Answers come
// from the last checkpoint's symbol table alone — mapped, never decoded: no
// facts, records, graph or disk walk — since a hint rides along with every
// Grep and must cost less than the read it saves (target p99 50 ms).
#include "cli/hook_hint.hpp"
#include "cli/verbs.hpp"
#include "engine/cache/overlay.hpp"
#include "engine/cache/view_codec.hpp"
#include "engine/cache/workspace_root.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/handles.hpp"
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

struct Indexed {
    fs::path root;
    /// The cache directory holding its checkpoint: its own, or a worktree's base.
    fs::path cache_dir;
    bool base = false;
};

/// The workspace `dir` belongs to, as a command run there finds it; nullopt when it has
/// no index.
std::optional<Indexed> indexed_root(const fs::path& dir, const cache::CacheEnv& cache) {
    fs::path root = cache::workspace_root_of(dir).root;
    std::error_code ec;
    if (auto own = cache::cache_dir_for(root, cache); fs::exists(own / cache::index_file, ec)) {
        return Indexed{std::move(root), std::move(own)};
    }
    if (auto base = cache::default_base_dir(root, cache)) {
        return Indexed{std::move(root), std::move(*base), true};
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
    const fs::path base = cwd.empty() ? env.cwd : core::path_from_utf8(cwd);
    const std::string path = optional_string(tool_input.field("path"));
    const fs::path at =
        path.empty() ? base : base / core::path_from_utf8(path); // an absolute path replaces base
    const auto workspace = indexed_root(at, env.cache);
    if (!workspace) {
        return {};
    }
    const auto checkpoint = cache::CheckpointFile::open(workspace->cache_dir);
    cache::verify_symbols(*checkpoint);
    analysis::index::SymbolTable table;
    cache::adopt_symbols(checkpoint, table);
    const indexer::Handles handles(table);
    std::vector<HintMatch> matches;
    for (const auto& word : words) {
        auto rows = indexer::rows_named(table, word);
        if (workspace->base) { // another checkout's index: it may know files this one has not
            std::error_code ec;
            std::erase_if(rows, [&](const indexer::Row r) {
                return !fs::exists(workspace->root / core::path_from_utf8(table.path(r)), ec);
            });
        }
        HintMatch m{word, {}, rows.size()};
        for (std::size_t i = 0; i < rows.size() && i < symbols_per_word; ++i) {
            const auto r = rows[i];
            m.symbols.push_back(
                {std::string(analysis::graph::to_string(table.kind[r])),
                 std::string(table.qualified_name(r)),
                 std::string(table.path(r)) + ":" + std::to_string(table.start_line[r] + 1),
                 handles.of(table, r)});
        }
        matches.push_back(std::move(m));
    }
    // The shell may stand somewhere else by now: name the root unless this is it.
    std::error_code ec;
    const bool from_root = fs::weakly_canonical(base, ec) == workspace->root;
    const std::string text =
        hint_text(matches, from_root ? std::string() : workspace->root.string());
    return text.empty() ? std::string() : hook_output(text);
}

} // namespace

Exit run_hook(std::span<const std::string_view> args, const CliEnv& env) {
    try {
        if (const Parsed parsed = parse(args); parsed.help) {
            env.out << help_text(parsed.topic);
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
