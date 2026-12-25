// Explore ranking (slice 13): query terms → lexical seeds → a short random
// walk with restart. A new file beside queries.cpp so the walk-shaped and
// lookup-shaped queries stay untouched.
#include "engine/index/explore_rank.hpp"

#include "analysis/index/beside_code.hpp"
#include "analysis/search/symbol_search.hpp"
#include "engine/index/callers.hpp"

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
           c == '#' || c == '-' || c == '\\' || u >= 0x80U;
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

/// `src/a.py:Till.run`: the path before the name, or before a line; all of `t` for a path
/// alone.
std::string_view path_part(std::string_view t) {
    const auto slash = t.rfind('/');
    return t.substr(0, t.find(':', slash == std::string_view::npos ? 0 : slash));
}

void classify(std::string_view raw, std::vector<QueryTerm>& out) {
    if (raw.size() > 1 && raw.front() == '#' && raw.size() <= 33 && is_hex(raw.substr(1))) {
        out.push_back({QueryTerm::Kind::handle, std::string(raw)});
        return;
    }
    while (raw.starts_with("./")) { // before trim, which takes the dot alone
        raw.remove_prefix(2);
    }
    std::string_view t = trim(raw);
    if (t.empty()) {
        return;
    }
    if (t.find('/') != std::string_view::npos) {
        const std::string_view path = path_part(t);
        // `:12`, `:12:5` and `:12-40` say where in the file, anything else what in it.
        const bool names = t.size() > path.size() + 1 && !all_digits(t.substr(path.size() + 1, 1));
        out.push_back(names ? QueryTerm{QueryTerm::Kind::qualified, std::string(t)}
                            : QueryTerm{QueryTerm::Kind::path, std::string(path)});
        return;
    }
    // `Till#run`, as Ruby and Java write a method; `#12` and `todo#12` are none.
    const auto hash = t.find('#');
    if (hash != std::string_view::npos && hash != 0 && hash + 1 < t.size() &&
        t.find_first_of("#-", hash + 1) == std::string_view::npos &&
        t.substr(0, hash).find('-') == std::string_view::npos &&
        std::isdigit(static_cast<unsigned char>(t[hash + 1])) == 0) {
        out.push_back({QueryTerm::Kind::qualified, std::string(t)});
        return;
    }
    if (t.find('-') != std::string_view::npos || hash != std::string_view::npos) {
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
        t.find_first_of(".\\") != std::string_view::npos || t.find("::") != std::string_view::npos;
    out.push_back({qualified ? QueryTerm::Kind::qualified : QueryTerm::Kind::name, std::string(t)});
}

/// Whether `term` is written as code is, so that a definition of that very name is
/// what it means: `openPool`, `open_pool`, `V8`, or a capital inside a sentence.
/// In a question any other word is English first (`pool`, `close`).
bool written_as_code(std::string_view term, bool opens_query) {
    const auto capital = [](char c) { return std::isupper(static_cast<unsigned char>(c)) != 0; };
    return std::any_of(term.begin() + 1, term.end(), capital) ||
           std::any_of(term.begin(), term.end(),
                       [](char c) {
                           return c == '_' || c == '$' ||
                                  std::isdigit(static_cast<unsigned char>(c)) != 0;
                       }) ||
           (capital(term.front()) && !opens_query);
}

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

/// What `text` names; of a name with a mark at its end (`empty?`, `save!`) the query's splitting
/// into words left that off.
std::vector<Row> rows_called(const IndexSnapshot& snap, const std::string& text,
                             std::string_view query) {
    auto rows = resolve_symbol(snap, text);
    for (const char mark : {'?', '!'}) {
        if (rows.empty() && query.find(text + mark) != std::string_view::npos) {
            rows = resolve_symbol(snap, text + mark);
        }
    }
    return rows;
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
    // Of a query of one word, `let!` or `empty?`, the mark is part of the name.
    if (raw.size() == 1 && raw.front().kind == QueryTerm::Kind::name) {
        std::string& name = raw.front().text;
        const auto begin = query.find_first_not_of(" `");
        const auto mark = begin + name.size();
        if (query.substr(begin).starts_with(name) && mark < query.size() &&
            (query[mark] == '!' || query[mark] == '?') &&
            query.find_first_not_of(" `", mark + 1) == std::string_view::npos) {
            name += query[mark];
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
    // Of a question that names nothing: its best answers, each at least half as good
    // as the first.
    constexpr std::size_t max_answers = 5;
    constexpr float answer_share = 0.5F;
    constexpr double restart = 0.5;
    constexpr int walk_steps = 3;
    constexpr std::size_t max_spread_edges = 64;
    constexpr double named_bonus = 10.0;
    // What stands beside the code (a heading, a config key) when code answers too: less
    // than the least of its answers.
    constexpr double beside_weight = 0.25;

    ExploreRanking out;
    out.terms = query_terms(query);
    const auto asked = snap.search().read(query);
    out.question = asked.question;
    const auto& t = snap.symbols();
    const auto beside = [&](Row r) { return analysis::index::beside_code(t, r); };
    std::unordered_map<std::uint32_t, double> seeds;
    std::unordered_map<Row, double> named; // and how well: 1 for a name typed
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
    auto hits = search(snap, query, lexical_hits);
    // `Session Manager` is SessionManager, before anything called Session or Manager.
    const auto joined = snap.search().joined(asked);
    for (const auto& [r, whole] : joined) {
        const double weight = whole ? 1.0 : 0.8;
        named.emplace(r, weight);
        seed(snap.row_node(r), weight);
    }
    TwinFiles twins(snap);
    if (out.question) {
        std::erase_if(hits,
                      [&](const auto& hit) { return twins.leaves_out(snap.row_file(hit.row)); });
    }
    bool code_named = !out.question && !joined.empty();
    // `Till open`: of all that is called `open` the one in Till is meant.
    std::set<std::string_view> types;
    for (const QueryTerm& term : out.terms) {
        if (out.terms.size() > 1 && term.kind != QueryTerm::Kind::path &&
            (!out.question || term.kind != QueryTerm::Kind::name ||
             written_as_code(term.text, query.starts_with(term.text)))) {
            for (const Row r : resolve_symbol(snap, term.text)) {
                if (t.kind[r] == analysis::graph::NodeKind::module ||
                    analysis::graph::names_type(t.kind[r])) {
                    types.insert(t.qualified_name(r));
                }
            }
        }
    }
    for (const QueryTerm& term : out.terms) {
        if (term.kind == QueryTerm::Kind::path) {
            if (const auto file = snap.file_index(term.text)) {
                seed_file(*file);
            } else {
                out.unmatched.push_back(term.text);
            }
            continue;
        }
        if (out.question && term.kind == QueryTerm::Kind::name &&
            !written_as_code(term.text, query.starts_with(term.text))) {
            continue; // the search weighs it with the rest of the question
        }
        auto rows = rows_called(snap, term.text, query);
        const auto meant = [&](Row r) { return member_of_any(snap, r, types); };
        if (term.kind == QueryTerm::Kind::name && std::ranges::any_of(rows, meant)) {
            std::erase_if(rows, [&](Row r) { return !meant(r); });
        }
        if (rows.empty() && term.kind == QueryTerm::Kind::qualified) {
            if (const auto file = snap.file_index(term.text)) {
                seed_file(*file);
                continue;
            }
        }
        if (rows.empty()) {
            // `src/a.py:gone`: the file is there to be read.
            if (const auto file = snap.file_index(path_part(term.text))) {
                seed_file(*file);
            }
            out.unmatched.push_back(term.text);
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
        std::ranges::stable_partition(rows, [&](Row r) { return !beside(r); });
        if (rows.size() > max_rows_per_name) {
            rows.resize(max_rows_per_name);
        }
        const double weight = joined.empty() ? 1.0 : 0.9;
        // A handle or `server.port` means that very thing, code or not.
        const bool exactly = term.kind != QueryTerm::Kind::name;
        for (const Row r : rows) {
            const double own = beside(r) && !exactly ? beside_weight : weight;
            named.emplace(r, own);
            seed(snap.row_node(r), own);
        }
        code_named = code_named || exactly || !beside(rows.front());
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
                auto& weight = named[hit.row];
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
    std::vector<std::pair<std::uint32_t, double>> neighbours; // per-call scratch
    const auto collect = [&](const QueryEdges& edges) {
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
                if (neighbours.size() < max_spread_edges) {
                    collect(g.in(entry.first));
                }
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
        const auto name = named.find(ref.row);
        const bool is_named = name != named.end();
        if (!is_named && std::ranges::find(twins.left_out(), snap.row_file(ref.row),
                                           &TwinFile::file) != twins.left_out().end()) {
            continue;
        }
        out.symbols.push_back({ref.row, mass + (is_named ? named_bonus * name->second : 0.0),
                               is_named, beside(ref.row)});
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
