// `explore`: the primary tool. Its text layout is a public contract — dz
// parses it with two regexes (developerz.ai packages/review/src/
// related-context.ts:373-460, packages/agent/src/repo-qa.ts:54), pinned by
// tests/engine/mcp/dz_format_test.cpp and the goldens in
// tests/engine/mcp/fixtures/explore/. Changing a line shape needs a
// superseding ADR (0012).
#include "engine/core/one_line.hpp"
#include "engine/index/explore_rank.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/source_block.hpp"
#include "index/explore_walk.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/explore_blast.hpp"
#include "mcp/tools/explore_files.hpp"
#include "mcp/tools/explore_sites.hpp"
#include "mcp/tools/explore_source.hpp"

#include <algorithm>
#include <atomic>
#include <map>
#include <ranges>
#include <set>

namespace ulsp::mcp {
namespace {

using indexer::IndexSnapshot;
using indexer::RankedSymbol;
using indexer::Row;

constexpr std::size_t ranked_limit = 40;
constexpr std::size_t relation_lines_per_kind = 10;
/// Source shown per name a query names exactly (a name defined in many
/// places: the best ranked; the rest are listed).
constexpr std::size_t focus_per_name = 3;

/// Kept for the frame, the not-shown list and the closing note, of an answer of `budget`.
std::size_t reserve_chars(std::size_t budget) {
    return std::min<std::size_t>(1600, budget / 4);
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

struct Asked {
    indexer::ExploreRanking ranking;
    std::string instead; // the name it is about, where the one that was asked for is a slip of it
};

/// One name that nothing has and that is a slip away from another is answered for that one.
Asked rank(const ToolEnv& env, const std::string& query) {
    const auto of = [&](std::string_view asked) {
        return indexer::rank_for_explore(*env.snap, env.root, asked, ranked_limit);
    };
    Asked out{of(query), {}};
    const auto& first = out.ranking;
    // What is still to be read may have the very name.
    if (env.cut_short || first.question || !first.found || !first.files.empty() ||
        first.terms.size() != 1 || first.unmatched.size() != 1) {
        return out;
    }
    if (auto near = detail::near_name(*env.snap, first.unmatched.front())) {
        if (auto other = of(*near); other.found && other.unmatched.empty() && !other.question) {
            out = {std::move(other), std::move(*near)};
        }
    }
    return out;
}

/// What the list of dependents is about where the query names no symbol: what is in the files it
/// names, or else the best of what was found.
std::vector<Row> unnamed_blast(const IndexSnapshot& snap, const indexer::ExploreRanking& ranking) {
    constexpr std::size_t shown = 5;
    std::vector<Row> out;
    for (const auto& r : ranking.symbols) {
        if (out.size() < shown && !indexer::container(snap.symbols(), r.row) &&
            std::ranges::binary_search(ranking.files, snap.row_file(r.row))) {
            out.push_back(r.row);
        }
    }
    return out.empty() ? std::vector<Row>{ranking.symbols.front().row} : out;
}

struct NotShown {
    std::string text; // the list, "" when there is nothing in it
    std::string ask;  // the names that a query for their source has; "" for what nobody asked for
};

/// What was ranked and has no source here; `told`: indices into the ranking that have.
NotShown not_shown(const IndexSnapshot& snap, const indexer::ExploreRanking& ranking,
                   const std::set<std::size_t>& told, bool focused) {
    constexpr std::size_t names_asked = 6;
    constexpr std::size_t names_per_file = 6;
    // A test's name may be a sentence: no query finds it, its handle does.
    constexpr std::size_t longest_name = 48;
    // Beside names that were typed, only what is in the files shown: who uses them and what they
    // call is above, and what else is near them nobody asked for.
    const bool names_alone = focused && !ranking.question && ranking.unmatched.empty();
    std::set<std::uint32_t> shown(ranking.files.begin(), ranking.files.end());
    std::set<std::string> names_told;
    for (const std::size_t i : told) {
        const Row row = ranking.symbols[i].row;
        shown.insert(snap.row_file(row));
        names_told.insert(indexer::view(snap, snap.row_node(row)).name);
    }
    std::map<std::string, std::vector<std::string>> hidden;
    std::vector<std::string> order;
    std::vector<std::string> names;
    for (std::size_t i = 0; i < ranking.symbols.size(); ++i) {
        const auto& symbol = ranking.symbols[i];
        const auto file = snap.row_file(symbol.row);
        const bool beside = names_alone && !shown.contains(file);
        if (told.contains(i) ||
            (!symbol.named && (beside || indexer::container(snap.symbols(), symbol.row)))) {
            continue;
        }
        const auto v = indexer::view(snap, snap.row_node(symbol.row));
        if (!hidden.contains(v.path)) {
            order.push_back(v.path);
        }
        hidden[v.path].push_back(v.name + ":" + std::to_string(v.line));
        const bool asked = symbol.named || std::ranges::binary_search(ranking.files, file);
        // Asked for by a name that others have, whose source is here, it would be left out again.
        const bool by_handle = v.name.size() > longest_name || v.name.find(' ') != v.name.npos ||
                               names_told.contains(v.name);
        std::string name = by_handle ? indexer::symbol_handle(snap, symbol.row) : v.name;
        if (names.size() < names_asked && (asked || !names_alone) &&
            std::ranges::find(names, name) == names.end()) {
            names.push_back(std::move(name));
        }
    }
    NotShown out;
    if (hidden.empty()) {
        return out;
    }
    out.text = "**Not shown above — explore these names for their source**\n\n";
    // Focused, the neighbours are context, not the answer: fewer listed.
    const std::size_t files_listed = focused ? 5 : 12;
    for (const auto& path : order | std::views::take(files_listed)) {
        const auto& in = hidden[path];
        out.text += "- " + path + ": ";
        for (std::size_t n = 0; n < in.size() && n < names_per_file; ++n) {
            out.text += (n == 0 ? "" : ", ") + in[n];
        }
        out.text += in.size() > names_per_file
                        ? ", +" + std::to_string(in.size() - names_per_file) + " more\n"
                        : "\n";
    }
    if (order.size() > files_listed) {
        out.text += "- ... and " + std::to_string(order.size() - files_listed) + " more files\n";
    }
    for (const auto& name : names) {
        out.ask += (out.ask.empty() ? "" : " ") + name;
    }
    return out;
}

/// The call that asks `params`: a `next:` that asks the same again keeps its bounds.
render::Call call_of(const ExploreParams& params) {
    render::Call out{"explore", {{"query", render::quote(params.query)}}};
    if (params.max_files) {
        out = out.with("max_files", std::to_string(*params.max_files));
    }
    if (params.budget_chars) {
        out = out.with("budget_chars", std::to_string(*params.budget_chars));
    }
    return params.dedup ? out.with("dedup", "true") : out;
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
    const Asked asked = rank(env, params.query);
    const auto& ranking = asked.ranking;
    const auto& instead = asked.instead;
    const auto typed = params.query.substr(0, params.query.find('\n'));
    std::string head = "**Exploration: " + typed + "**\n\n";
    if (!instead.empty()) {
        head += "No symbol is called `" + typed + "`. This is about the nearest name, `" + instead +
                "`.\n\n";
    }
    if (ranking.symbols.empty() && !ranking.files.empty()) {
        head += detail::not_indexed(snap, ranking.absent) +
                detail::not_searched(snap, ranking.unsearched);
        f = detail::about_files(env, ranking, std::move(head), budget, max_files);
        f.summary += detail::unmatched_terms(snap, ranking) + detail::written_words(snap, ranking);
        return f;
    }
    if (!ranking.absent.empty() && (ranking.symbols.empty() || !ranking.found)) {
        return detail::absent_files(snap, ranking.absent, std::move(head), call_of(params), budget);
    }
    // A handle that nothing has is no word to look for.
    const bool stale = ranking.unmatched.size() == ranking.terms.size() &&
                       std::ranges::all_of(ranking.terms, [](const indexer::QueryTerm& term) {
                           return term.kind == indexer::QueryTerm::Kind::handle;
                       });
    if (ranking.symbols.empty() || !ranking.found || (stale && !ranking.terms.empty())) {
        f = detail::not_found(snap, params.query, call_of(params), "query");
        f.cap = budget;
        return f;
    }

    auto files = detail::files_of(snap, ranking.symbols);
    const std::size_t files_found = files.size();

    head += detail::not_indexed(snap, ranking.absent);
    head += "Found " + std::to_string(ranking.symbols.size()) + " symbols across " +
            std::to_string(files.size()) + " files.\n\n" + detail::not_read(snap, ranking.files) +
            detail::not_searched(snap, ranking.unsearched);
    std::vector<Row> blast;
    const bool code_named = std::ranges::any_of(files, &detail::FileGroup::code);
    for (const auto& r : ranking.symbols) {
        // Nothing calls a heading: it has a line only where no code is meant.
        if (r.named && (!r.beside || !code_named)) {
            blast.push_back(r.row);
        }
    }
    if (blast.empty()) {
        blast = unnamed_blast(snap, ranking);
    }
    // Focused: the query names symbols. Their uses (each site's line) and
    // their callees replace the walked neighbours' source and relationships.
    std::set<std::size_t> focus; // ranking indices
    std::vector<Row> focus_rows;
    {
        std::map<std::string, std::size_t, std::less<>> per_name;
        for (std::size_t i = 0; i < ranking.symbols.size(); ++i) {
            const Row row = ranking.symbols[i].row;
            if (ranking.symbols[i].named && !indexer::container(t, row) &&
                per_name[std::string(t.name(row))]++ < focus_per_name) {
                focus.insert(i);
                focus_rows.push_back(row);
            }
        }
    }
    const bool focused = !focus.empty();
    if (files.size() > max_files) {
        files.resize(max_files);
    }
    detail::SourceChoice choice(env, ranking, std::move(files), focus);

    // The source asked for is the answer: what is said about it gets what that leaves, and
    // half of the budget at least.
    const std::size_t room = budget - reserve_chars(budget);
    const std::size_t about = room - std::min(choice.wanted() * 10 / 9, room / 2);
    std::atomic<bool> partial{false};
    detail::read_users(env, focus_rows);
    head += detail::fit_blast(detail::blast_radius(env, blast, partial), about / 2);
    head += "\n";
    if (focused) {
        const auto rest = [&] { return about > head.size() ? about - head.size() : 0; };
        detail::SourceCache site_sources(snap, env.root);
        const auto uses = detail::call_sites(env, site_sources, focus_rows, rest(), partial);
        head += detail::fit_uses(uses, rest());
        head += detail::fit_lines(detail::namesakes(snap, focus_rows), rest());
        head += detail::fit_lines(detail::callees(snap, focus_rows), rest());
    } else {
        head += relationships(snap, ranking.symbols);
    }
    const std::size_t source_budget = (room > head.size() ? room - head.size() : 0) * 9 / 10;
    choice.fill(source_budget);

    std::string source = "**Source Code**\n\n> Verbatim source re-read from disk on this call, "
                         "line-numbered like a Read: treat each block as already read.\n\n";
    bool truncated = false;
    std::size_t remaining = source_budget;
    std::size_t sent_before = 0;
    std::set<std::size_t> told; // ranking indices: the source is here, or was sent before
    // It is read already, so it is shown however late it is: what the searches left out, the
    // answer says, and without the source there is no answer.
    for (std::size_t s = 0; s < choice.files().size(); ++s) {
        const auto& rec = *snap.files()[choice.files()[s].file];
        const auto& src = choice.source(s);
        const std::string lang = detail::fence_language(snap, choice.files()[s].file);
        if (src.state() != render::SourceFile::State::fresh) {
            const bool whole = src.state() == render::SourceFile::State::drifted &&
                               detail::run_chars(src, 1, src.line_count()) + 200 < remaining;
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
        std::vector<std::size_t> ranked; // of `rows`
        std::vector<Row> again;
        for (const std::size_t i : choice.shown(s)) {
            const Row row = ranking.symbols[i].row;
            auto key = detail::source_key(snap, row);
            if (params.dedup && env.session != nullptr && env.session->sent(key)) {
                again.push_back(row);
                told.insert(i);
                continue;
            }
            const auto body = detail::body_runs(t, ranking.symbols[i]);
            runs.insert(runs.end(), body.begin(), body.end());
            if (body.size() == 1) { // else its middle is left out
                f.sources.push_back(
                    {std::move(key), render::numbered(src, body[0].first, body[0].last)});
            }
            rows.push_back(row);
            ranked.push_back(i);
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
        for (const std::size_t i : ranked) {
            const auto first = t.start_line[ranking.symbols[i].row] + 1;
            if (block.find("\n" + std::to_string(first) + "\t") != std::string::npos) {
                told.insert(i); // else the budget cut the block before it
            }
        }
        source += header + block + "\n";
        remaining -= std::min(remaining, header.size() + block.size() + 1);
    }

    const NotShown left = not_shown(snap, ranking, told, focused);
    std::string rest = left.text;
    for (const auto& [file, of] : ranking.twins) {
        rest += "- " + snap.files()[file]->path + " defines nearly the same as " +
                snap.files()[of]->path + "\n";
    }

    f.body = head + source + rest;
    f.status = partial ? "partial" : "ok";
    if (partial) {
        f.retry_after_s = 1;
    }
    f.summary =
        (instead.empty() ? std::string()
                         : "no symbol is called " + render::quote(typed) + ", this is about " +
                               instead + "; ") +
        std::to_string(ranking.symbols.size()) + " symbols across " + std::to_string(files_found) +
        " files; source for " + std::to_string(told.size() - sent_before) +
        (sent_before == 0 ? "" : " (" + std::to_string(sent_before) + " sent earlier)") +
        (truncated ? " (truncated to budget)" : "") + ", ≈" +
        std::to_string(render::estimate_tokens(f.body.size())) + " tokens" +
        detail::unmatched_terms(snap, ranking) + detail::written_words(snap, ranking) +
        detail::unknown_words(ranking) +
        (ranking.unsearched.empty()
             ? ""
             : "; text not searched: " + snap.files()[ranking.unsearched.front().file]->path +
                   (ranking.unsearched.size() == 1
                        ? ""
                        : ", +" + std::to_string(ranking.unsearched.size() - 1) + " more")) +
        (ranking.absent.empty()
             ? ""
             : "; not indexed: " + core::one_line(ranking.absent.front().path) +
                   (ranking.absent.size() == 1
                        ? ""
                        : ", +" + std::to_string(ranking.absent.size() - 1) + " more"));
    if (!left.ask.empty()) {
        f.next.push_back({"explore", {{"query", render::quote(left.ask)}}});
    }
    f.next.push_back(detail::impact_of({indexer::symbol_handle(snap, blast.front())}));
    return f;
}

ToolSpec explore_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "explore",
        .description =
            "Who calls X, is X used, how does Y work: one call answers it. Takes `Class.method`, "
            "names, #handles or a question, with the file if known: its text is read too. Returns "
            "every use as path:line, the tests and the source. Unlike a text search it says which "
            "definition each use means, or that it is uncertain. What breaks if X changes: "
            "`impact`.",
        .arguments = {arg::required(arg::text("query", "A question or names", 2000)),
                      arg::integer("max_files", 1, 20, std::nullopt,
                                   "Files with source; default 4, 5 or 8 by repository size"),
                      detail::budget_argument(),
                      arg::flag("dedup",
                                "Source already sent this session is named, not repeated")},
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
