#include "analysis/search/symbol_search.hpp"

#include "analysis/rank/score.hpp"
#include "analysis/search/fuzzy.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::search {
namespace {

// Fuzzy DP runs on at most this many trigram candidates per token: a
// 2-3 character token can match a large share of a big workspace, and the
// prefix array already serves those best.
constexpr std::size_t kMaxFuzzyCandidates = 4000;
constexpr std::size_t kMaxTypoCandidates = 300;
constexpr std::size_t kMaxBm25Candidates = 200;

// `geo::Circle::area`, `App#run` -> `geo.circle.area`, `app.run`.
std::string dotted(std::string_view qualified) {
    std::string out;
    for (std::size_t i = 0; i < qualified.size(); ++i) {
        const char c = qualified[i];
        if (c == ':' || c == '#' || c == '.') {
            if (!out.empty() && out.back() != '.') {
                out += '.';
            }
        } else {
            out += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
    }
    return out;
}

/// The saved bytes past their header, once it says they are of this table.
BytesIn saved_for(const index::SymbolTable& table, std::string_view saved) {
    BytesIn in(saved, "search::SymbolSearch");
    if (in.pod<std::uint64_t>() != table.size()) {
        in.fail("saved for a table of another size");
    }
    return in;
}

/// Every live row has one name: with fewer, a lookup would find nothing and call it an answer.
void load_names(PrefixIndex& names, BytesIn& in, const index::SymbolTable& table) {
    names.load(in, table.size());
    if (names.size() != table.live_count()) {
        in.fail(std::to_string(names.size()) + " names saved for " +
                std::to_string(table.live_count()) + " symbols");
    }
}

void keep_best(FlatMap<index::Row, float>& m, index::Row r, float s) {
    auto [it, inserted] = m.try_emplace(r, s);
    if (!inserted && it->second < s) {
        it->second = s;
    }
}

} // namespace

SymbolSearch::SymbolSearch(const index::SymbolTable& table) : table_(table) {
    for (index::Row r = 0; r < table.size(); ++r) {
        if (!table.live(r)) {
            continue;
        }
        trigrams_.add(r, table.name(r));
        prefix_.add(r, table.name(r));
        bm25_.add(r, {.name = table.name(r),
                      .qualified_name = table.qualified_name(r),
                      .path = table.path(r),
                      .doc_head = table.doc_head(r)});
    }
    trigrams_.finish();
    prefix_.finish();
    bm25_.finish();
}

SymbolSearch::SymbolSearch(const index::SymbolTable& table, std::string_view saved)
    : table_(table) {
    BytesIn in = saved_for(table, saved);
    trigrams_.load(in, table.size());
    load_names(prefix_, in, table);
    bm25_.load(in, table.size());
    in.expect_done();
}

PrefixIndex SymbolSearch::saved_names(const index::SymbolTable& table, std::string_view saved) {
    BytesIn in = saved_for(table, saved);
    TrigramIndex::skip(in);
    PrefixIndex names;
    load_names(names, in, table);
    return names;
}

std::string SymbolSearch::save() const {
    BytesOut out;
    out.pod(static_cast<std::uint64_t>(table_.size()));
    trigrams_.save(out);
    prefix_.save(out);
    bm25_.save(out);
    return out.take();
}

void SymbolSearch::name_candidates(std::string_view token, FlatMap<index::Row, float>& out) const {
    const FuzzyPattern pattern(token);
    std::size_t strong = 0;
    auto consider = [&](index::Row r, float s) {
        if (table_.live(r)) {
            strong += s >= 0.5F ? 1 : 0;
            keep_best(out, r, s);
        }
    };
    for (const auto r : prefix_.exact(token)) {
        consider(r, 1.0F);
    }
    for (const auto r : prefix_.prefix(token, 64)) {
        consider(r, pattern.match(table_.name(r)).value_or(0.9F));
    }
    const auto norm = normalize(token);
    if (norm.size() >= 2) {
        for (const auto r : trigrams_.all_of(token, kMaxFuzzyCandidates)) {
            if (const auto s = pattern.match(table_.name(r))) {
                consider(r, *s);
            }
        }
    }
    if (strong > 0 || norm.size() < 4) {
        return; // the name matched as typed: no typo to forgive
    }
    // Typo fallback: a typo breaks up to three trigrams, so ask for a third.
    const auto trigrams = norm.size() - 2;
    // One edit breaks at most four trigrams (a transposition touches two
    // characters); long tokens forgive two edits (fuzzy::typo_match).
    const std::size_t broken = norm.size() >= 8 ? 8 : 4;
    const auto min_shared = trigrams > broken ? trigrams - broken : std::size_t{1};
    for (const auto r : trigrams_.some_of(
             token, min_shared, static_cast<std::uint32_t>(table_.size()), kMaxTypoCandidates)) {
        if (const auto s = pattern.typo(table_.name(r))) {
            consider(r, *s);
        }
    }
}

std::vector<Hit> SymbolSearch::search(std::string_view query, const SearchOptions& options) const {
    const auto q = parse_query(query);
    FlatMap<index::Row, float> names;
    for (const auto& token : q.names) {
        name_candidates(token, names);
    }
    // BM25 answers questions and rescues names that matched nothing well; a
    // code-shaped query that already hit by name does not pay for it.
    const auto strong =
        std::ranges::count_if(names, [](const auto& e) { return e.second >= 0.5F; });
    std::vector<index::Row> named;
    named.reserve(names.size());
    for (const auto& [r, s] : names) {
        named.push_back(r);
    }
    Bm25Index::Scores bm;
    if (q.question || strong == 0) {
        bm = bm25_.score(q.terms, kMaxBm25Candidates, named);
    }
    const bool wants_tests =
        std::ranges::any_of(q.terms, [](const std::string& t) { return t.starts_with("test"); });
    std::vector<std::string> qualified;
    qualified.reserve(q.qualified.size());
    for (const auto& s : q.qualified) {
        qualified.push_back(dotted(s));
    }
    // The best `limit` so far, the worst of them on top. A candidate is
    // first held against the ceiling of its score (name, BM25 and PageRank
    // are at hand; kind, path and qualified name are three more columns to
    // read) and turned away when even that cannot displace the worst kept.
    const auto better = [](const Hit& a, const Hit& b) {
        return a.score != b.score ? a.score > b.score : a.row < b.row;
    };
    std::vector<Hit> hits;
    if (options.limit == 0) {
        return hits;
    }
    hits.reserve(std::min(options.limit, names.size() + bm.best.size()));
    const float most_boost = (qualified.empty() ? 1.0F : 2.0F) * (q.path.empty() ? 1.0F : 2.0F);
    // `name` and `bm25` are the row's raw scores, 0 for the one it does not have.
    auto score_row = [&](index::Row r, float name, float bm25) {
        rank::Features f;
        f.name = name;
        if (bm25 > 0 && bm.max > 0) {
            f.bm25 = bm25 / bm.max;
        }
        f.pagerank = table_.pr_score[r];
        f.symbol_count = static_cast<std::uint32_t>(table_.size());
        const float ceiling = rank::score_ceiling(f.name, f.bm25, f.pagerank, f.symbol_count,
                                                  !options.focus_path.empty()) *
                              most_boost;
        if (hits.size() == options.limit && ceiling < hits.front().score) {
            return;
        }
        f.proximity = rank::proximity(options.focus_path, table_.path(r));
        f.kind = table_.kind[r];
        f.deprioritized =
            !wants_tests &&
            (table_.flags[r] & (index::symbol_flags::test | index::symbol_flags::vendored)) != 0;
        float boost = 1.0F;
        if (!qualified.empty()) {
            const auto qn = dotted(table_.qualified_name(r));
            const bool match = std::ranges::any_of(
                qualified, [&](const std::string& s) { return qn == s || qn.ends_with("." + s); });
            boost *= match ? 2.0F : 0.6F;
        }
        if (!q.path.empty()) {
            const auto p = table_.path(r);
            boost *= p.ends_with(q.path) || p.find(q.path) != std::string_view::npos ? 2.0F : 0.4F;
        }
        const Hit hit{r, rank::score(f) * boost};
        if (hit.score > ceiling) {
            throw core::InvariantError(
                "search::SymbolSearch::search",
                "row " + std::to_string(r) + " scores " + std::to_string(hit.score) +
                    ", above its ceiling " + std::to_string(ceiling),
                "rank::score_ceiling must bound rank::score: change them together");
        }
        if (hit.score <= 0) {
            return;
        }
        if (hits.size() < options.limit) {
            hits.push_back(hit);
            std::ranges::push_heap(hits, better);
        } else if (better(hit, hits.front())) {
            std::ranges::pop_heap(hits, better);
            hits.back() = hit;
            std::ranges::push_heap(hits, better);
        }
    };
    std::size_t at = 0; // names iterates in the order `named` was filled
    for (const auto& [r, s] : names) {
        score_row(r, s, bm.of.empty() ? 0.0F : bm.of[at]);
        ++at;
    }
    for (const auto& hit : bm.best) {
        if (table_.live(hit.row) && !names.contains(hit.row)) {
            score_row(hit.row, 0.0F, hit.score);
        }
    }
    std::ranges::sort_heap(hits, better);
    return hits;
}

} // namespace ulsp::analysis::search
