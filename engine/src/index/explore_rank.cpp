// Explore ranking (slice 13): query terms → lexical seeds → a short random
// walk with restart. A new file beside queries.cpp so the walk-shaped and
// lookup-shaped queries stay untouched.
#include "engine/index/explore_rank.hpp"

#include "analysis/index/beside_code.hpp"
#include "analysis/rank/score.hpp"
#include "analysis/search/symbol_search.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/path_scope.hpp"
#include "index/explore_terms.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <unordered_map>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

/// `query` without the route it names: `GET` there is no method of that name, and the path
/// no file's.
std::string without_route(std::string_view query, const analysis::search::ParsedQuery& asked) {
    std::string out(query);
    const auto path = out.rfind(asked.path); // the last one named
    if (path == std::string::npos) {
        return out;
    }
    const auto method = asked.method.empty() ? path : std::min(out.rfind(asked.method, path), path);
    out.erase(method, path + asked.path.size() - method);
    return out;
}

/// The files `text` is the path of: that one, or all that end in it (`till.py`) or are in it
/// (`src/shop`).
std::vector<std::uint32_t> files_called(const IndexSnapshot& snap, std::string_view text) {
    if (const auto file = snap.file_index(text)) {
        return {*file};
    }
    while (text.ends_with('/')) {
        text.remove_suffix(1);
    }
    std::vector<std::uint32_t> out;
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        const std::string_view path = snap.files()[f]->path;
        const bool ends = path.size() > text.size() && path.ends_with(text) &&
                          path[path.size() - text.size() - 1] == '/';
        if (!text.empty() && (ends || is_within(path, text))) {
            out.push_back(f);
        }
    }
    return out;
}

/// What a query names, and how well: 1 for a name typed.
struct Named {
    double weight = 0;
    /// What its place takes off what the walk says (SymbolSearch::place).
    double penalty = 1;
    /// Its place among what is named as well as it, best 1; unset: the walk says.
    std::optional<double> place;
};

/// Whether the definition `row` is a member of one of `types`: in a part of it, or outside it
/// (`int Gate::run() {}`).
bool member_of_any(const IndexSnapshot& snap, Row row, const std::set<std::string_view>& types) {
    const auto& t = snap.symbols();
    const auto is_one = [&](Row type) {
        return type != analysis::index::SymbolTable::kNoRow &&
               types.contains(t.qualified_name(type));
    };
    return is_one(t.parent[row]) || is_one(member_of(snap, row));
}

/// `text`, with the mark after it in `query` where a definition's name has that too: `cold?`,
/// `save!`. The splitting into words left it off. In a sentence `?` is the question's when there is
/// a `cold` as well.
std::string with_mark(const IndexSnapshot& snap, const std::string& text, std::string_view query) {
    const auto named = [&](const std::string& spec, std::string_view end) {
        const auto rows = resolve_symbol(snap, spec);
        return std::ranges::any_of(rows, [&](Row r) {
            return snap.symbols().name(r).ends_with(end) && spec.ends_with(snap.symbols().name(r));
        });
    };
    const bool sentence = query.find(' ') != std::string_view::npos;
    for (const char mark : {'?', '!'}) {
        const std::string marked = text + mark;
        if (query.find(marked) != std::string_view::npos &&
            named(marked, marked.substr(text.size())) &&
            (mark == '!' || !sentence || !named(text, ""))) {
            return marked;
        }
    }
    return text;
}

bool dependency_or_structure(EdgeKind kind) noexcept {
    return kind != EdgeKind::co_changes;
}

} // namespace

ExploreRanking rank_for_explore(const IndexSnapshot& snap, std::string_view query,
                                std::size_t limit) {
    constexpr std::size_t max_rows_per_name = 8;
    constexpr std::size_t lexical_hits = 20;
    // Of a question that names nothing: its best answers, each at least half as good
    // as the first.
    constexpr std::size_t max_answers = 5;
    // Of a path that is several files', a directory's: more say where, not what.
    constexpr std::size_t max_files_shown = 8;
    constexpr float answer_share = 0.5F;
    constexpr double restart = 0.5;
    constexpr int walk_steps = 3;
    constexpr std::size_t max_spread_edges = 64;
    constexpr double named_bonus = 10.0;
    // What stands beside the code (a heading, a config key) when code answers too: less
    // than the least of its answers.
    constexpr double beside_weight = 0.25;

    ExploreRanking out;
    const auto asked = snap.search().read(query);
    const auto lower = ranked_lower(snap);
    // `Session Manager` is SessionManager, before anything called Session or Manager.
    auto joined = snap.search().joined(asked, lower);
    const auto& t = snap.symbols();
    const auto is_route = [&](const auto& named) {
        return t.kind[named.row] == analysis::graph::NodeKind::route;
    };
    if (snap.file_index(asked.path)) {
        std::erase_if(joined, is_route);
    }
    const bool routed = std::ranges::any_of(joined, is_route);
    out.terms = query_terms(routed ? without_route(query, asked) : std::string(query));
    out.question = asked.question;
    const auto beside = [&](Row r) { return analysis::index::beside_code(t, r); };
    std::unordered_map<std::uint32_t, double> seeds;
    std::unordered_map<Row, Named> named;
    std::set<Row> exactly;         // a handle or `server.port` means that very thing, code or not
    std::set<std::uint32_t> files; // named by their path
    const auto seed = [&](std::uint32_t node, double weight) {
        if (node != kNoIndex) {
            seeds[node] += weight;
        }
    };
    const auto seed_file = [&](std::uint32_t file) {
        seed(snap.file_node(file), 0.3);
        for (const Row r : snap.rows_of_file(file)) {
            if (t.parent[r] == analysis::index::SymbolTable::kNoRow) {
                seed(snap.row_node(r), 0.6);
            }
        }
    };
    const auto seed_files = [&](std::string_view path) {
        const auto called = files_called(snap, path);
        files.insert(called.begin(), called.end());
        for (const auto file : called | std::views::take(max_files_shown)) {
            seed_file(file);
        }
        return !called.empty();
    };
    // Before the terms: their lookups then use the names of the search this
    // loads, not a second copy of them.
    auto hits = search(snap, query, lexical_hits);
    // The i-th of what is named with this weight. What its owner ranks lower comes after all
    // of them; `alone`: the query has nothing else to say which of them is meant.
    const auto name_row = [&](Row r, double weight, std::size_t i, bool alone) {
        constexpr double lowered = 0.95;
        const auto at = snap.search().place(asked, r, false, lower);
        named.emplace(
            r, Named{at.lowered ? lowered * weight : weight, static_cast<double>(at.penalty),
                     alone ? std::optional(1.0 / static_cast<double>(i + 1)) : std::nullopt});
        seed(snap.row_node(r), weight);
    };
    for (std::size_t i = 0; i < joined.size(); ++i) {
        const auto& [r, whole] = joined[i];
        const double weight = whole ? 1.0 : 0.8;
        name_row(r, weight, i, whole);
    }
    TwinFiles twins(snap);
    if (out.question) {
        std::erase_if(hits,
                      [&](const auto& hit) { return twins.leaves_out(snap.row_file(hit.row)); });
    }
    out.terms = methods_or_words(snap, std::move(out.terms));
    bool code_named = !out.question && !joined.empty();
    // `Till open`: of all that is called `open` the one in Till is meant.
    std::set<std::string_view> types;
    for (const QueryTerm& term : out.terms) {
        if (out.terms.size() > 1 && term.kind != QueryTerm::Kind::path &&
            (!out.question || term.kind != QueryTerm::Kind::name || written_as_code(term.text))) {
            for (const Row r : resolve_symbol(snap, term.text)) {
                if (t.kind[r] == analysis::graph::NodeKind::module ||
                    analysis::graph::names_type(t.kind[r])) {
                    types.insert(t.qualified_name(r));
                }
            }
        }
    }

    struct Resolved {
        std::vector<Row> rows;
        bool exactly = false;
        bool as_code = false; // written as code is
    };

    std::vector<Resolved> resolved_terms;
    for (const QueryTerm& term : out.terms) {
        if (term.kind == QueryTerm::Kind::path) {
            if (!seed_files(term.text)) {
                out.unmatched.push_back(term.text);
            }
            continue;
        }
        const bool as_code = term.kind != QueryTerm::Kind::name || written_as_code(term.text);
        if (out.question && !as_code) {
            continue; // the search weighs it with the rest of the question
        }
        const std::string called = with_mark(snap, term.text, query);
        auto rows = resolve_symbol(snap, called);
        // `Till` is the class, and its constructor no more a member that is meant than that is.
        const auto meant = [&](Row r) { return member_of_any(snap, name_owner(snap, r), types); };
        if (term.kind == QueryTerm::Kind::name && std::ranges::any_of(rows, meant)) {
            std::erase_if(rows, [&](Row r) { return !meant(r); });
        }
        if (out.question && term.kind == QueryTerm::Kind::name && !rows.empty() &&
            std::ranges::none_of(rows, [&](Row r) { return t.name(r) == called; })) {
            continue; // `PayBridge`, of `paybridge`: perhaps, says the search
        }
        if (rows.empty()) {
            if (term.kind == QueryTerm::Kind::name) {
                if (const auto file = snap.file_index(term.text)) { // `Makefile`
                    seed_file(*file);
                }
                out.unmatched.push_back(term.text);
            } else if (!seed_files(term.text)) {
                seed_files(path_part(term.text)); // `src/a.py:gone`: there to be read
                out.unmatched.push_back(term.text);
            }
            continue;
        }
        if (term.kind == QueryTerm::Kind::name && std::ranges::all_of(rows, beside)) {
            // A heading has a capital where the key of that name has none: one topic.
            for (const Row r : snap.exact(term.text)) { // whatever its case
                if (rows.size() < max_rows_per_name && beside(r) &&
                    std::ranges::find(rows, r) == rows.end()) {
                    rows.push_back(r);
                }
            }
        }
        resolved_terms.push_back({std::move(rows), term.kind != QueryTerm::Kind::name, as_code});
    }
    const bool any_as_code = std::ranges::any_of(resolved_terms, &Resolved::as_code);
    for (auto& [rows, exact, as_code] : resolved_terms) {
        // `lib/till.py open`: the one there. Others of the name are other things.
        const auto there = [&](Row r) { return files.contains(snap.row_file(r)); };
        if (std::ranges::any_of(rows, there)) {
            std::erase_if(rows, [&](Row r) { return !there(r); });
        }
        snap.search().best_first(asked, rows, lower);
        std::ranges::stable_partition(rows, [&](Row r) { return !beside(r); });
        if (rows.size() > max_rows_per_name) {
            rows.resize(max_rows_per_name);
        }
        const double weight = (joined.empty() ? 1.0 : 0.9) * (any_as_code && !as_code ? 0.9 : 1.0);
        // Alone in the query, a name has no other to be near to.
        const bool alone = out.terms.size() == 1 && joined.empty();
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const Row r = rows[i];
            const double own = beside(r) && !exact ? beside_weight : weight;
            name_row(r, own, i, alone);
            if (exact) {
                exactly.insert(r);
            }
        }
        code_named = code_named || exact || !beside(rows.front());
    }
    const bool resolved = !seeds.empty(); // a term is a name, a path or a handle here
    const float top = hits.empty() ? 1.0F : std::max(hits.front().score, 1e-6F);
    // A question that names no code, a name spelled wrong, or one only headings and config
    // keys have (`authentication`): the best the search found, the code among it first.
    const bool only_beside = !named.empty();
    if (!code_named && (out.question || !resolved || only_beside)) {
        std::set<std::uint32_t> answers; // a C/C++ function's declarations are one
        for (const auto& hit : hits) {
            if (hit.score < answer_share * top || answers.size() == max_answers) {
                break;
            }
            if (answers.insert(snap.graph().canonical(snap.row_node(hit.row))).second) {
                const auto share = static_cast<double>(hit.score / top);
                auto& weight = named[hit.row].weight;
                weight = std::max(weight, beside(hit.row) ? beside_weight * share : share);
            }
        }
    }
    const auto unknown = snap.search().unknown(asked);
    out.unknown = unknown.words;
    std::erase_if(out.unknown, is_filler); // `what calls serve`: nobody looks for `calls`
    out.found = resolved || !unknown.all;
    for (const auto& hit : hits) {
        seed(snap.row_node(hit.row), 0.5 * static_cast<double>(hit.score / top));
    }

    // Random walk with restart, sparse: three steps stay local to the seeds.
    double total = 0;
    for (const auto& [node, w] : seeds) {
        total += w;
    }
    std::unordered_map<std::uint32_t, double> restart_mass;
    for (const auto& [node, w] : seeds) {
        restart_mass[node] = w / std::max(total, 1e-9);
    }
    std::unordered_map<std::uint32_t, double> x = restart_mass;
    const QueryGraph& g = snap.graph();
    // A namespace, a module or a file contains everything in it: mass that
    // reaches one would spread to unrelated symbols, so it stops there.
    const auto container = [&](std::uint32_t node) {
        const NodeRef& ref = g.ref(node);
        if (ref.row == kNoIndex) {
            return true;
        }
        return t.kind[ref.row] == analysis::graph::NodeKind::module;
    };
    // (node, weight): a candidate edge (`x.size()` → one of 30 `size`s) is
    // worth 1/candidates of a resolved one.
    using Neighbours = std::vector<std::pair<std::uint32_t, double>>;
    const auto neighbours_of = [&](std::uint32_t node) {
        Neighbours found;
        if (container(node)) {
            return found;
        }
        for (const EdgeSide side : {out_side, in_side}) {
            for (const QueryEdge& e :
                 g.first(node, side, max_spread_edges - found.size(), [&](const QueryEdge& edge) {
                     return dependency_or_structure(edge.kind) && !container(edge.node);
                 })) {
                found.emplace_back(
                    e.node, e.candidates > 1 ? 1.0 / static_cast<double>(e.candidates) : 1.0);
            }
        }
        return found;
    };
    // Whoever has mass at one step has it at the next.
    std::unordered_map<std::uint32_t, Neighbours> beside_it;
    for (int step = 0; step < walk_steps; ++step) {
        std::unordered_map<std::uint32_t, double> next;
        for (const auto& entry : restart_mass) {
            next[entry.first] += (1.0 - restart) * entry.second;
        }
        for (const auto& entry : x) {
            const auto [known, fresh] = beside_it.try_emplace(entry.first);
            if (fresh) {
                known->second = neighbours_of(entry.first);
            }
            const Neighbours& neighbours = known->second;
            double total_weight = 0;
            for (const auto& [other, w] : neighbours) {
                total_weight += w;
            }
            if (neighbours.empty()) {
                next[entry.first] += restart * entry.second;
                continue;
            }
            // Mass a guess does not carry stays where it is.
            const double unit = restart * entry.second / static_cast<double>(neighbours.size());
            for (const auto& [other, w] : neighbours) {
                next[other] += unit * w;
            }
            next[entry.first] += unit * (static_cast<double>(neighbours.size()) - total_weight);
        }
        x = std::move(next);
    }

    for (const auto& [node, mass] : x) {
        const NodeRef& ref = g.ref(node);
        if (ref.row == kNoIndex) {
            continue;
        }
        const auto name = named.find(ref.row);
        const bool is_named = name != named.end();
        if (!is_named && std::ranges::find(twins.left_out(), snap.row_file(ref.row),
                                           &TwinFile::file) != twins.left_out().end()) {
            continue;
        }
        const double score = is_named ? named_bonus * name->second.weight +
                                            name->second.place.value_or(mass * name->second.penalty)
                             : lower && lower(t.path(ref.row))
                                 ? mass * static_cast<double>(analysis::rank::kLoweredAnswer)
                                 : mass;
        out.symbols.push_back(
            {ref.row, score, is_named, beside(ref.row) && !exactly.contains(ref.row)});
    }
    std::sort(out.symbols.begin(), out.symbols.end(),
              [&](const RankedSymbol& a, const RankedSymbol& b) {
                  if (a.score != b.score) {
                      return a.score > b.score;
                  }
                  return a.row < b.row;
              });
    if (out.symbols.size() > limit) {
        out.symbols.resize(limit);
    }
    out.twins = twins.left_out();
    return out;
}

} // namespace ulsp::indexer
