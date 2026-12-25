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
#include "mcp/tools/explore_blast.hpp"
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
constexpr std::size_t relation_lines_per_kind = 10;
/// Source shown per name a query names exactly (a name defined in many
/// places: the best ranked; the rest are listed).
constexpr std::size_t focus_per_name = 3;
/// A body longer than this shows its head and its last line.
constexpr std::uint32_t max_body_lines = 60;
constexpr std::uint32_t body_head_lines = 40;
/// Kept for the frame, the not-shown list and the closing note.
constexpr std::size_t reserve_chars = 1600;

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
            if (!indexer::is_dependency(e.kind) || analysis::graph::is_candidate(e.kind) ||
                !members.contains(e.node) || e.node == from) {
                continue;
            }
            by_kind[static_cast<int>(e.kind)].push_back("- " + indexer::view(snap, from).name +
                                                        " → " + indexer::view(snap, e.node).name +
                                                        render::provenance(e));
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
    /// Holds code the query is about: before a document that only explains it.
    bool code = false;
    /// The best match in this file: whether it answers the query, not how many weak ones.
    double best = 0;
    /// Sum of every match, a tie-break between files whose best match is equal.
    double total = 0;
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
    return t.kind[row] == analysis::graph::NodeKind::module;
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

/// A question is answered by the words it has that mean something here: which did not.
std::string unknown_words(const indexer::ExploreRanking& ranking) {
    constexpr std::size_t shown = 3;
    std::string out;
    for (std::size_t i = 0; ranking.question && i < ranking.unknown.size() && i < shown; ++i) {
        out += (i == 0 ? "; nothing here says " : ", ") + render::quote(ranking.unknown[i]);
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
    if (ranking.symbols.empty() || !ranking.found) {
        f = detail::not_found(snap, params.query, {"explore", {}}, "query");
        f.cap = budget;
        return f;
    }

    std::map<std::uint32_t, FileGroup> groups;
    for (std::size_t i = 0; i < ranking.symbols.size(); ++i) {
        const auto file = snap.row_file(ranking.symbols[i].row);
        auto& g = groups[file];
        g.file = file;
        g.best = std::max(g.best, ranking.symbols[i].score);
        g.total += ranking.symbols[i].score;
        g.code = g.code || (ranking.symbols[i].named && !ranking.symbols[i].beside);
        g.symbols.push_back(i);
    }
    std::vector<FileGroup> files;
    files.reserve(groups.size());
    for (auto& [file, g] : groups) {
        files.push_back(std::move(g));
    }
    std::stable_sort(files.begin(), files.end(), [](const FileGroup& a, const FileGroup& b) {
        if (a.code != b.code) {
            return a.code;
        }
        if (a.best != b.best) {
            return a.best > b.best;
        }
        return a.total > b.total;
    });

    std::string head = "**Exploration: " + params.query.substr(0, params.query.find('\n')) +
                       "**\n\nFound " + std::to_string(ranking.symbols.size()) +
                       " symbols across " + std::to_string(files.size()) + " files.\n\n";
    std::vector<Row> blast;
    const bool code_named = std::ranges::any_of(files, &FileGroup::code);
    for (const auto& r : ranking.symbols) {
        // Nothing calls a heading: it has a line only where no code is meant.
        if (r.named && (!r.beside || !code_named) && blast.size() < max_blast_lines) {
            blast.push_back(r.row);
        }
    }
    if (blast.empty()) {
        blast.push_back(ranking.symbols.front().row);
    }
    bool partial = false;
    head += detail::blast_radius(env, blast, partial);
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
        head += detail::call_sites(env, site_sources, focus_rows, partial) +
                detail::callees(snap, focus_rows);
    } else {
        head += relationships(snap, ranking.symbols);
    }

    // Source: the top files, symbols chosen greedily by score per token.
    if (files.size() > max_files) {
        files.resize(max_files);
    }

    // Focused, the named symbols come first, code before what stands beside it; walked
    // neighbours get a quarter of the source budget, and only for a question, or when
    // some query term named nothing.
    struct Pool {
        std::vector<render::Candidate> candidates;
        std::vector<std::pair<std::size_t, std::size_t>> owner; // (file slot, ranking index)
    };

    Pool named_pool;
    Pool beside_pool;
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
            Pool& pool = focused && !focus.contains(i)             ? walked_pool
                         : code_named && ranking.symbols[i].beside ? beside_pool
                                                                   : named_pool;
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
    fill(beside_pool, source_budget > filled ? source_budget - filled : 0);
    if (focused && (ranking.question || !ranking.unmatched.empty())) {
        const std::size_t left = source_budget > filled ? source_budget - filled : 0;
        fill(walked_pool, std::min(left, source_budget / 4));
    }

    std::string source = "**Source Code**\n\n> Verbatim source re-read from disk on this call, "
                         "line-numbered like a Read: treat each block as already read.\n\n";
    bool truncated = false;
    std::size_t remaining = source_budget;
    std::size_t sent_before = 0;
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
        std::vector<Row> again;
        for (const std::size_t i : shown[s]) {
            const Row row = ranking.symbols[i].row;
            auto key = detail::source_key(snap, row);
            if (params.dedup && env.session != nullptr && env.session->sent(key)) {
                again.push_back(row);
                continue;
            }
            const auto body = body_runs(t, row);
            runs.insert(runs.end(), body.begin(), body.end());
            if (body.size() == 1) { // else its middle is left out
                f.sources.push_back(
                    {std::move(key), render::numbered(src, body[0].first, body[0].last)});
            }
            rows.push_back(row);
        }
        if (!again.empty()) {
            const std::string line = "**`" + rec.path + "`** — " + kinds_list(snap, again) +
                                     ": source sent earlier in this session (dedup:false "
                                     "resends it)\n\n";
            source += line;
            remaining -= std::min(remaining, line.size());
            sent_before += again.size();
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

    for (const auto& [file, of] : ranking.twins) {
        rest += "- " + snap.files()[file]->path + " defines nearly the same as " +
                snap.files()[of]->path + "\n";
    }

    f.body = head + source + rest;
    f.status = partial ? "partial" : "ok";
    f.missing = !ranking.unmatched.empty();
    if (partial) {
        f.retry_after_s = 1;
    }
    f.summary =
        std::to_string(ranking.symbols.size()) + " symbols across " +
        std::to_string(groups.size()) + " files; source for " +
        std::to_string(shown_rank.size() - sent_before) +
        (sent_before == 0 ? "" : " (" + std::to_string(sent_before) + " sent earlier)") +
        (truncated ? " (truncated to budget)" : "") + ", ≈" +
        std::to_string(render::estimate_tokens(f.body.size())) + " tokens" +
        (ranking.unmatched.empty()
             ? ""
             : "; no exact match for " + std::to_string(ranking.unmatched.size()) + " terms") +
        unknown_words(ranking);
    if (!hidden_names.empty()) {
        std::string q;
        for (const auto& n : hidden_names) {
            q += (q.empty() ? "" : " ") + n;
        }
        f.next.push_back({"explore", {{"query", render::quote(q)}}});
    }
    f.next.push_back(detail::impact_of({indexer::symbol_handle(snap, blast.front())}));
    return f;
}

ToolSpec explore_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "explore",
        .description =
            "Answers a question about this code in one call. Takes a question, symbol names, paths "
            "or #handles; returns the source that matters with line numbers, its callers and what "
            "a change to it breaks: what a grep and several file reads would find.",
        .arguments = {arg::required(
                          arg::text("query", "A question, or names, paths, #handles", 2000)),
                      arg::integer("max_files", 1, 20, std::nullopt,
                                   "Files with source; default 4, 5 or 8 by repository size"),
                      detail::budget_argument(),
                      arg::flag("dedup",
                                "Name source already sent this session instead of repeating it")},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    ExploreParams p;
                    p.query = args.text("query");
                    p.max_files = args.optional_count("max_files");
                    p.budget_chars = args.optional_count("budget_chars");
                    p.dedup = args.flag("dedup");
                    return explore(env, p);
                });
            },
        .meta = R"j({"anthropic/alwaysLoad":true})j",
    };
}

} // namespace ulsp::mcp
