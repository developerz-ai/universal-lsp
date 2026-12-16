// `explore`: the primary tool. Its text layout is a public contract — dz
// parses it with two regexes (developerz.ai packages/review/src/
// related-context.ts:373-460, packages/agent/src/repo-qa.ts:54), pinned by
// tests/engine/mcp/dz_format_test.cpp and the goldens in
// tests/engine/mcp/fixtures/explore/. Changing a line shape needs a
// superseding ADR (0012).
#include "engine/index/explore_rank.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/source_block.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/explore_sites.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace ulsp::mcp {
namespace {

using indexer::IndexSnapshot;
using indexer::RankedSymbol;
using indexer::Row;

constexpr std::size_t ranked_limit = 40;
constexpr std::size_t max_blast_lines = 8;
constexpr std::size_t caller_files_shown = 3;
constexpr std::size_t tests_shown = 3;
constexpr std::size_t relation_lines_per_kind = 10;
constexpr std::uint32_t test_hops = 3;
/// Source shown per name a query names exactly (a name defined in many
/// places: the best ranked; the rest are listed).
constexpr std::size_t focus_per_name = 3;
/// A body longer than this shows its head and its last line.
constexpr std::uint32_t max_body_lines = 60;
constexpr std::uint32_t body_head_lines = 40;
/// Kept for the frame, the not-shown list and the closing note.
constexpr std::size_t reserve_chars = 1600;

std::string backticked(const std::vector<std::string>& items, std::size_t shown) {
    std::string out;
    for (std::size_t i = 0; i < items.size() && i < shown; ++i) {
        out += (i == 0 ? "`" : ", `") + items[i] + "`";
    }
    if (items.size() > shown) {
        out += " +" + std::to_string(items.size() - shown) + " more";
    }
    return out;
}

/// ``- `Name` (path:LINE) — N callers in `a`, `b` +K more; tests: `t`  #handle``
std::string blast_line(const IndexSnapshot& snap, Row row) {
    const auto node = snap.row_node(row);
    const indexer::NodeView v = indexer::view(snap, node);
    std::set<std::uint32_t> callers;
    std::vector<std::string> files;
    std::size_t uncertain = 0;
    for (const auto& e : snap.graph().entity_in(node)) {
        if (!analysis::graph::is_call(e.kind) || e.node == node) {
            continue;
        }
        const indexer::NodeView c = indexer::view(snap, e.node);
        if (detail::is_test_path(c.path) || !callers.insert(e.node).second) {
            continue;
        }
        if (!detail::provenance(e).empty()) {
            ++uncertain;
        }
        if (std::find(files.begin(), files.end(), c.path) == files.end()) {
            files.push_back(c.path);
        }
    }
    std::string out = "- `" + v.name + "` (" + v.path + ":" + std::to_string(v.line) + ") — ";
    if (callers.empty()) {
        out += "0 callers";
    } else {
        out += std::to_string(callers.size()) +
               (callers.size() == 1 ? " caller in " : " callers in ") +
               backticked(files, caller_files_shown);
        if (uncertain != 0) {
            out += " (" + std::to_string(uncertain) + " uncertain)";
        }
    }
    // Test discovery: a test that maybe calls this still names one to run.
    const auto im = indexer::impact(snap, {node}, test_hops, 2000, true);
    out += im.tests.empty() ? "; no tests found within 3 caller hops"
                            : "; tests: " + backticked(im.tests, tests_shown);
    return out + "  " + indexer::symbol_handle(snap, row) + "\n";
}

std::string relationships(const IndexSnapshot& snap, const std::vector<RankedSymbol>& ranked) {
    std::set<std::uint32_t> members;
    for (const auto& r : ranked) {
        members.insert(snap.row_node(r.row));
    }
    std::map<int, std::vector<std::string>> by_kind;
    for (const auto& r : ranked) {
        const auto from = snap.row_node(r.row);
        for (const auto& e : snap.graph().out(from)) {
            // Candidate edges are guesses (`x.size()` → every `size`): noise here.
            if (!detail::dependency(e.kind) || analysis::graph::is_candidate(e.kind) ||
                !members.contains(e.node) || e.node == from) {
                continue;
            }
            by_kind[static_cast<int>(e.kind)].push_back("- " + indexer::view(snap, from).name +
                                                        " → " + indexer::view(snap, e.node).name +
                                                        detail::provenance(e));
        }
    }
    if (by_kind.empty()) {
        return {};
    }
    std::string out = "**Relationships**\n\n";
    for (auto& [kind, lines] : by_kind) {
        std::sort(lines.begin(), lines.end());
        lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
        out +=
            "**" +
            std::string(analysis::graph::to_string(static_cast<analysis::graph::EdgeKind>(kind))) +
            ":**\n";
        for (std::size_t i = 0; i < lines.size() && i < relation_lines_per_kind; ++i) {
            out += lines[i] + "\n";
        }
        if (lines.size() > relation_lines_per_kind) {
            out +=
                "- ... and " + std::to_string(lines.size() - relation_lines_per_kind) + " more\n";
        }
        out += "\n";
    }
    return out;
}

struct FileGroup {
    std::uint32_t file = 0;
    double score = 0;
    std::vector<std::size_t> symbols; // indices into the ranking
};

/// Characters a run of lines costs when rendered `<n>\t<text>\n`.
std::size_t run_chars(const render::SourceFile& src, std::uint32_t first, std::uint32_t last) {
    std::size_t n = 0;
    for (std::uint32_t l = first; l <= last && l <= src.line_count(); ++l) {
        n += std::to_string(l).size() + 2 + src.line(l).size();
    }
    return n;
}

/// A definition's lines: all of a short one; the head and the last line of a
/// long one (the gap marker says the middle was left out).
std::vector<render::LineRun> body_runs(const analysis::index::SymbolTable& t, Row row) {
    const std::uint32_t first = t.start_line[row] + 1;
    const std::uint32_t last = t.end_line[row] + 1;
    if (last - first + 1 <= max_body_lines) {
        return {{first, last}};
    }
    return {{first, first + body_head_lines - 1}, {last, last}};
}

/// Containers (a namespace, a module) span whole files: never their source.
bool container(const analysis::index::SymbolTable& t, Row row) {
    const auto k = t.kind[row];
    return k == analysis::graph::NodeKind::module || k == analysis::graph::NodeKind::namespace_;
}

std::string kinds_list(const IndexSnapshot& snap, const std::vector<Row>& rows) {
    std::string out;
    constexpr std::size_t shown = 12;
    for (std::size_t i = 0; i < rows.size() && i < shown; ++i) {
        const auto v = indexer::view(snap, snap.row_node(rows[i]));
        out += (i == 0 ? "" : ", ") + v.name + "(" + v.kind + ")";
    }
    if (rows.size() > shown) {
        out += ", +" + std::to_string(rows.size() - shown) + " more";
    }
    return out;
}

} // namespace

render::Frame explore(const ToolEnv& env, const ExploreParams& params) {
    const IndexSnapshot& snap = *env.snap;
    const auto& t = snap.symbols();
    const auto tier = env.tier();
    const std::size_t budget = render::resolve_budget(params.budget_chars, tier);
    const std::size_t max_files = params.max_files.value_or(tier.files);
    render::Frame f;
    f.cap = budget;
    const auto ranking = indexer::rank_for_explore(snap, params.query, ranked_limit);
    if (ranking.symbols.empty()) {
        f = detail::not_found(snap, params.query, "explore");
        f.cap = budget;
        return f;
    }

    std::map<std::uint32_t, FileGroup> groups;
    for (std::size_t i = 0; i < ranking.symbols.size(); ++i) {
        const auto file = snap.row_file(ranking.symbols[i].row);
        auto& g = groups[file];
        g.file = file;
        g.score += ranking.symbols[i].score;
        g.symbols.push_back(i);
    }
    std::vector<FileGroup> files;
    files.reserve(groups.size());
    for (auto& [file, g] : groups) {
        files.push_back(std::move(g));
    }
    std::stable_sort(files.begin(), files.end(),
                     [](const FileGroup& a, const FileGroup& b) { return a.score > b.score; });

    std::string head = "**Exploration: " + params.query.substr(0, params.query.find('\n')) +
                       "**\n\nFound " + std::to_string(ranking.symbols.size()) +
                       " symbols across " + std::to_string(files.size()) + " files.\n\n";
    std::vector<Row> blast;
    for (const auto& r : ranking.symbols) {
        if (r.named && blast.size() < max_blast_lines) {
            blast.push_back(r.row);
        }
    }
    if (blast.empty()) {
        blast.push_back(ranking.symbols.front().row);
    }
    head += "**Blast radius — what depends on these (update/verify before editing)**\n\n";
    for (const Row r : blast) {
        head += blast_line(snap, r);
    }
    head += "\n";

    // Focused: the query names symbols. Their uses (each site's line) and
    // their callees replace the walked neighbours' source and relationships.
    std::set<std::size_t> focus; // ranking indices
    std::vector<Row> focus_rows;
    {
        std::map<std::string, std::size_t, std::less<>> per_name;
        for (std::size_t i = 0; i < ranking.symbols.size(); ++i) {
            const Row row = ranking.symbols[i].row;
            if (ranking.symbols[i].named && !container(t, row) &&
                per_name[std::string(t.name(row))]++ < focus_per_name) {
                focus.insert(i);
                focus_rows.push_back(row);
            }
        }
    }
    const bool focused = !focus.empty();
    if (focused) {
        detail::SourceCache site_sources(snap, env.root);
        head +=
            detail::call_sites(snap, site_sources, focus_rows) + detail::callees(snap, focus_rows);
    } else {
        head += relationships(snap, ranking.symbols);
    }

    // Source: the top files, symbols chosen greedily by score per token.
    if (files.size() > max_files) {
        files.resize(max_files);
    }

    // Focused, the named symbols come first; walked neighbours get a quarter
    // of the source budget, and only when some query term named nothing (a
    // question, not a list of names).
    struct Pool {
        std::vector<render::Candidate> candidates;
        std::vector<std::pair<std::size_t, std::size_t>> owner; // (file slot, ranking index)
    };

    Pool named_pool;
    Pool walked_pool;
    std::vector<render::SourceFile> sources;
    for (std::size_t s = 0; s < files.size(); ++s) {
        sources.push_back(render::SourceFile::read(env.root, *snap.files()[files[s].file]));
        for (const std::size_t i : files[s].symbols) {
            const Row row = ranking.symbols[i].row;
            if (container(t, row)) {
                continue;
            }
            std::size_t chars = 0;
            if (sources.back().state() == render::SourceFile::State::fresh) {
                for (const auto& run : body_runs(t, row)) {
                    chars += run_chars(sources.back(), run.first, run.last);
                }
            }
            Pool& pool = focused && !focus.contains(i) ? walked_pool : named_pool;
            pool.candidates.push_back({ranking.symbols[i].score, chars});
            pool.owner.emplace_back(s, i);
        }
    }
    const std::size_t used = head.size() + reserve_chars;
    const std::size_t source_budget = (budget > used ? budget - used : 0) * 9 / 10;
    std::vector<std::vector<std::size_t>> shown(files.size());
    std::set<std::size_t> shown_rank;
    std::size_t filled = 0;
    const auto fill = [&](const Pool& pool, std::size_t capacity) {
        for (const std::size_t c : render::greedy_fill(pool.candidates, capacity)) {
            if (pool.candidates[c].chars != 0) {
                shown[pool.owner[c].first].push_back(pool.owner[c].second);
                shown_rank.insert(pool.owner[c].second);
                filled += pool.candidates[c].chars;
            }
        }
    };
    fill(named_pool, source_budget);
    if (focused && !ranking.unmatched.empty()) {
        const std::size_t left = source_budget > filled ? source_budget - filled : 0;
        fill(walked_pool, std::min(left, source_budget / 4));
    }

    std::string source = "**Source Code**\n\n> Verbatim source re-read from disk on this call, "
                         "line-numbered like a Read: treat each block as already read.\n\n";
    bool truncated = false;
    bool partial = false;
    std::size_t remaining = source_budget;
    for (std::size_t s = 0; s < files.size(); ++s) {
        if (env.deadline.passed()) {
            partial = true;
            break;
        }
        const auto& rec = *snap.files()[files[s].file];
        const auto& src = sources[s];
        const std::string lang = detail::fence_language(snap, files[s].file);
        if (src.state() != render::SourceFile::State::fresh) {
            const bool whole = src.state() == render::SourceFile::State::drifted &&
                               run_chars(src, 1, src.line_count()) + 200 < remaining;
            source += "**`" + rec.path + "`** — " +
                      (src.state() == render::SourceFile::State::missing
                           ? "missing on disk since indexing; not shown\n\n"
                       : whole ? "changed on disk since indexing; whole file\n\n"
                               : "changed on disk since indexing; not shown (settle, then "
                                 "explore again)\n\n");
            if (whole) {
                const std::string block =
                    render::fenced(src, {{1, src.line_count()}}, lang, remaining, truncated);
                source += block + "\n";
                remaining -= std::min(remaining, block.size());
            }
            continue;
        }
        std::vector<render::LineRun> runs;
        std::vector<Row> rows;
        for (const std::size_t i : shown[s]) {
            const Row row = ranking.symbols[i].row;
            if (params.dedup && env.session != nullptr &&
                env.session->seen(rec.path + ":" + std::to_string(t.start_line[row]) + "-" +
                                  std::to_string(t.end_line[row]) + "@" +
                                  std::to_string(rec.content.low))) {
                continue;
            }
            for (const auto& run : body_runs(t, row)) {
                runs.push_back(run);
            }
            rows.push_back(row);
        }
        if (runs.empty()) {
            continue;
        }
        const std::string header = "**`" + rec.path + "`** — " + kinds_list(snap, rows) + "\n\n";
        const std::string block =
            render::fenced(src, render::merge_runs(std::move(runs)), lang,
                           remaining > header.size() ? remaining - header.size() : 0, truncated);
        source += header + block + "\n";
        remaining -= std::min(remaining, header.size() + block.size() + 1);
    }

    std::map<std::string, std::vector<std::string>> hidden;
    std::vector<std::string> hidden_order;
    std::vector<std::string> hidden_names;
    for (std::size_t i = 0; i < ranking.symbols.size(); ++i) {
        if (shown_rank.contains(i)) {
            continue;
        }
        const auto v = indexer::view(snap, snap.row_node(ranking.symbols[i].row));
        if (!hidden.contains(v.path)) {
            hidden_order.push_back(v.path);
        }
        hidden[v.path].push_back(v.name + ":" + std::to_string(v.line));
        if (hidden_names.size() < 6 &&
            std::find(hidden_names.begin(), hidden_names.end(), v.name) == hidden_names.end()) {
            hidden_names.push_back(v.name);
        }
    }
    std::string rest;
    if (!hidden.empty()) {
        rest = "**Not shown above — explore these names for their source**\n\n";
        // Focused, the neighbours are context, not the answer: fewer listed.
        const std::size_t files_listed = focused ? 5 : 12;
        for (std::size_t i = 0; i < hidden_order.size() && i < files_listed; ++i) {
            const auto& names = hidden[hidden_order[i]];
            rest += "- " + hidden_order[i] + ": ";
            for (std::size_t n = 0; n < names.size() && n < 6; ++n) {
                rest += (n == 0 ? "" : ", ") + names[n];
            }
            rest += names.size() > 6 ? ", +" + std::to_string(names.size() - 6) + " more\n" : "\n";
        }
        if (hidden_order.size() > files_listed) {
            rest +=
                "- ... and " + std::to_string(hidden_order.size() - files_listed) + " more files\n";
        }
    }

    f.body = head + source + rest;
    f.status = partial ? "partial" : "ok";
    if (partial) {
        f.retry_after_s = 1;
    }
    f.summary =
        std::to_string(ranking.symbols.size()) + " symbols across " +
        std::to_string(groups.size()) + " files; source for " + std::to_string(shown_rank.size()) +
        (truncated ? " (truncated to budget)" : "") + ", ≈" +
        std::to_string(render::estimate_tokens(f.body.size())) + " tokens" +
        (ranking.unmatched.empty()
             ? ""
             : "; no exact match for " + std::to_string(ranking.unmatched.size()) + " terms");
    if (!hidden_names.empty()) {
        std::string q;
        for (const auto& n : hidden_names) {
            q += (q.empty() ? "" : " ") + n;
        }
        f.next.push_back("explore " + detail::json_args({{"query", render::quote(q)}}));
    }
    f.next.push_back(
        "impact " +
        detail::json_args(
            {{"handles", "[" + render::quote(indexer::symbol_handle(snap, blast.front())) + "]"}}));
    return f;
}

ToolSpec explore_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "explore",
        .description =
            "The primary code question tool. Takes a question or a bag of symbol names, "
            "paths or #handles; returns in one call the blast radius of the named symbols "
            "(callers, tests), their relationships, and verbatim line-numbered source of "
            "the relevant symbols grouped by file — read-equivalent, so a follow-up file "
            "read is rarely needed. Answers stay under a size budget; what did not fit is "
            "listed for a next call.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("query":{"type":"string","maxLength":2000,"description":"A question or symbol names, paths, #handles"},)j"
            R"j("max_files":{"type":"integer","minimum":1,"maximum":20,"description":"Files with source (default by repo size: 4/5/8)"},)j"
            R"j("budget_chars":{"type":"integer","minimum":2000,"maximum":24000,"description":"Answer size cap in characters (default by repo size: 13k/18k/24k)"},)j"
            R"j("dedup":{"type":"boolean","description":"Reference source already sent in this session instead of resending it (default false)"},)j"
            R"j("projectPath":{"type":"string","description":"Optional; must be the served workspace"}},)j"
            R"j("required":["query"],"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "explore",
                                        {"query", "max_files", "budget_chars", "dedup"});
                    ExploreParams p;
                    p.query = args.require_string("query", 2000);
                    if (const auto n = args.integer("max_files", 1, 20)) {
                        p.max_files = static_cast<std::size_t>(*n);
                    }
                    if (const auto n = args.integer("budget_chars", 1, 1'000'000)) {
                        p.budget_chars = static_cast<std::size_t>(*n);
                    }
                    p.dedup = args.boolean("dedup", false);
                    return explore(env, p);
                });
            },
        .meta = R"j({"anthropic/alwaysLoad":true})j",
    };
}

} // namespace ulsp::mcp
