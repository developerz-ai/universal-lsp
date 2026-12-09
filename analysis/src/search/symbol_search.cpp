#include "analysis/search/symbol_search.hpp"

#include "analysis/rank/score.hpp"
#include "analysis/search/fuzzy.hpp"
#include "analysis/search/query_parse.hpp"

#include <algorithm>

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
    BytesIn in(saved, "search::SymbolSearch");
    if (in.pod<std::uint64_t>() != table.size()) {
        in.fail("saved for a table of another size");
    }
    trigrams_.load(in, table.size());
    prefix_.load(in, table.size());
    bm25_.load(in, table.size());
    in.expect_done();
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
        consider(r, fuzzy_match(token, table_.name(r)).value_or(0.9F));
    }
    const auto norm = normalize(token);
    if (norm.size() >= 2) {
        for (const auto r : trigrams_.all_of(token, kMaxFuzzyCandidates)) {
            if (const auto s = fuzzy_match(token, table_.name(r))) {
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
        if (const auto s = typo_match(token, table_.name(r))) {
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
    const auto bm = q.question || strong == 0 ? bm25_.score(q.terms) : FlatMap<index::Row, float>{};
    float max_bm = 0;
    std::vector<std::pair<float, index::Row>> by_bm;
    for (const auto& [r, s] : bm) {
        max_bm = std::max(max_bm, s);
        by_bm.emplace_back(s, r);
    }
    if (by_bm.size() > kMaxBm25Candidates) {
        std::ranges::partial_sort(by_bm, by_bm.begin() + kMaxBm25Candidates, std::greater<>{});
        by_bm.resize(kMaxBm25Candidates);
    }
    FlatSet<index::Row> candidates;
    for (const auto& [r, s] : names) {
        candidates.insert(r);
    }
    for (const auto& [s, r] : by_bm) {
        if (table_.live(r)) {
            candidates.insert(r);
        }
    }
    const bool wants_tests =
        std::ranges::any_of(q.terms, [](const std::string& t) { return t.starts_with("test"); });
    std::vector<std::string> qualified;
    qualified.reserve(q.qualified.size());
    for (const auto& s : q.qualified) {
        qualified.push_back(dotted(s));
    }
    std::vector<Hit> hits;
    for (const auto r : candidates) {
        rank::Features f;
        if (const auto it = names.find(r); it != names.end()) {
            f.name = it->second;
        }
        if (const auto it = bm.find(r); it != bm.end() && max_bm > 0) {
            f.bm25 = it->second / max_bm;
        }
        f.pagerank = table_.pr_score[r];
        f.symbol_count = static_cast<std::uint32_t>(table_.size());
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
        const float s = rank::score(f) * boost;
        if (s > 0) {
            hits.push_back({r, s});
        }
    }
    std::ranges::sort(hits, [](const Hit& a, const Hit& b) {
        return a.score != b.score ? a.score > b.score : a.row < b.row;
    });
    if (hits.size() > options.limit) {
        hits.resize(options.limit);
    }
    return hits;
}

} // namespace ulsp::analysis::search
