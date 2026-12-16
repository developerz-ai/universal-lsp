// Explore ranking (slice 13): query terms → lexical seeds → a short random
// walk with restart. A new file beside queries.cpp so the walk-shaped and
// lookup-shaped queries stay untouched.
#include "engine/index/explore_rank.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <set>
#include <span>
#include <unordered_map>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

constexpr std::array<std::string_view, 96> filler{
    "a",      "about",   "all",     "an",    "and",    "any",    "are",     "as",     "at",
    "be",     "been",    "being",   "break", "breaks", "but",    "by",      "called", "calls",
    "can",    "change",  "changes", "code",  "could",  "do",     "does",    "doing",  "done",
    "each",   "explain", "find",    "for",   "from",   "happen", "happens", "has",    "have",
    "how",    "i",       "if",      "in",    "into",   "is",     "it",      "its",    "me",
    "modify", "more",    "most",    "my",    "no",     "not",    "of",      "on",     "or",
    "other",  "our",     "should",  "show",  "so",     "some",   "such",    "than",   "that",
    "the",    "their",   "them",    "then",  "there",  "these",  "they",    "this",   "those",
    "to",     "too",     "used",    "uses",  "using",  "very",   "was",     "we",     "were",
    "what",   "when",    "where",   "which", "while",  "who",    "why",     "will",   "with",
    "work",   "works",   "would",   "you",   "your",   "whole",
};

bool is_filler(std::string_view word) {
    std::string lower(word);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::find(filler.begin(), filler.end(), lower) != filler.end();
}

bool term_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || c == '$' || c == '.' || c == '/' || c == ':' ||
           c == '#' || c == '-' || u >= 0x80U;
}

bool is_hex(std::string_view s) {
    return std::all_of(s.begin(), s.end(),
                       [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
}

bool all_digits(std::string_view s) {
    return std::all_of(s.begin(), s.end(),
                       [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
}

std::string_view trim(std::string_view t) {
    const std::string_view edge = ".:,-#";
    while (!t.empty() && edge.find(t.back()) != std::string_view::npos) {
        t.remove_suffix(1);
    }
    while (!t.empty() && (t.front() == '.' || t.front() == ':' || t.front() == '-')) {
        t.remove_prefix(1);
    }
    return t;
}

/// `src/a.ts:12` → `src/a.ts`.
std::string_view strip_line(std::string_view t) {
    const auto colon = t.rfind(':');
    if (colon != std::string_view::npos && colon + 1 < t.size() &&
        all_digits(t.substr(colon + 1))) {
        return t.substr(0, colon);
    }
    return t;
}

void classify(std::string_view raw, std::vector<QueryTerm>& out) {
    if (raw.size() > 1 && raw.front() == '#' && raw.size() <= 33 && is_hex(raw.substr(1))) {
        out.push_back({QueryTerm::Kind::handle, std::string(raw)});
        return;
    }
    std::string_view t = trim(raw);
    if (t.empty()) {
        return;
    }
    if (t.find('/') != std::string_view::npos) {
        t = strip_line(t);
        while (t.starts_with("./")) {
            t.remove_prefix(2);
        }
        out.push_back({QueryTerm::Kind::path, std::string(t)});
        return;
    }
    if (t.find('-') != std::string_view::npos || t.find('#') != std::string_view::npos) {
        std::size_t start = 0;
        for (std::size_t i = 0; i <= t.size(); ++i) {
            if (i == t.size() || t[i] == '-' || t[i] == '#') {
                classify(t.substr(start, i - start), out);
                start = i + 1;
            }
        }
        return;
    }
    t = strip_line(t);
    if (t.size() < 2 || all_digits(t) || is_filler(t)) {
        return;
    }
    const bool qualified =
        t.find('.') != std::string_view::npos || t.find("::") != std::string_view::npos;
    out.push_back({qualified ? QueryTerm::Kind::qualified : QueryTerm::Kind::name, std::string(t)});
}

bool dependency_or_structure(EdgeKind kind) noexcept {
    return kind != EdgeKind::co_changes;
}

} // namespace

std::vector<QueryTerm> query_terms(std::string_view query) {
    std::vector<QueryTerm> raw;
    std::size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() && !term_char(query[i])) {
            ++i;
        }
        const std::size_t start = i;
        while (i < query.size() && term_char(query[i])) {
            ++i;
        }
        if (i > start) {
            classify(query.substr(start, i - start), raw);
        }
    }
    std::vector<QueryTerm> out;
    std::set<std::string> seen;
    for (auto& t : raw) {
        if (seen.insert(t.text).second) {
            out.push_back(std::move(t));
        }
    }
    return out;
}

ExploreRanking rank_for_explore(const IndexSnapshot& snap, std::string_view query,
                                std::size_t limit) {
    constexpr std::size_t max_rows_per_name = 8;
    constexpr std::size_t lexical_hits = 20;
    constexpr double restart = 0.5;
    constexpr int walk_steps = 3;
    constexpr std::size_t max_spread_edges = 64;
    constexpr double named_bonus = 10.0;

    ExploreRanking out;
    out.terms = query_terms(query);
    const auto& t = snap.symbols();
    std::unordered_map<std::uint32_t, double> seeds;
    std::set<Row> named;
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
    // Before the terms: their lookups then use the names of the search this
    // loads, not a second copy of them.
    const auto hits = search(snap, query, lexical_hits);
    for (const QueryTerm& term : out.terms) {
        if (term.kind == QueryTerm::Kind::path) {
            if (const auto file = snap.file_index(term.text)) {
                seed_file(*file);
            } else {
                out.unmatched.push_back(term.text);
            }
            continue;
        }
        auto rows = resolve_symbol(snap, term.text);
        if (rows.empty() && term.kind == QueryTerm::Kind::qualified) {
            if (const auto file = snap.file_index(term.text)) {
                seed_file(*file);
                continue;
            }
        }
        if (rows.empty()) {
            out.unmatched.push_back(term.text);
            continue;
        }
        if (rows.size() > max_rows_per_name) {
            rows.resize(max_rows_per_name);
        }
        for (const Row r : rows) {
            named.insert(r);
            seed(snap.row_node(r), 1.0);
        }
    }
    const float top = hits.empty() ? 1.0F : std::max(hits.front().score, 1e-6F);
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
        const auto k = t.kind[ref.row];
        return k == analysis::graph::NodeKind::module || k == analysis::graph::NodeKind::namespace_;
    };
    // (node, weight): a candidate edge (`x.size()` → one of 30 `size`s) is
    // worth 1/candidates of a resolved one.
    std::vector<std::pair<std::uint32_t, double>> neighbours; // per-call scratch
    const auto collect = [&](QueryEdges edges) {
        for (const QueryEdge& e : edges) {
            if (neighbours.size() == max_spread_edges) {
                return;
            }
            if (dependency_or_structure(e.kind) && !container(e.node)) {
                neighbours.emplace_back(
                    e.node, e.candidates > 1 ? 1.0 / static_cast<double>(e.candidates) : 1.0);
            }
        }
    };
    for (int step = 0; step < walk_steps; ++step) {
        std::unordered_map<std::uint32_t, double> next;
        for (const auto& entry : restart_mass) {
            next[entry.first] += (1.0 - restart) * entry.second;
        }
        for (const auto& entry : x) {
            neighbours.clear();
            if (!container(entry.first)) {
                collect(g.out(entry.first));
                collect(g.in(entry.first));
            }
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
        const bool is_named = named.contains(ref.row);
        out.symbols.push_back({ref.row, mass + (is_named ? named_bonus : 0.0), is_named});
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
    return out;
}

} // namespace ulsp::indexer
