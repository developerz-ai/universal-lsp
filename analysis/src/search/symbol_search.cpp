#include "analysis/search/symbol_search.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/rank/score.hpp"
#include "analysis/search/fuzzy.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/core/error.hpp"
#include "hit_lists.hpp"
#include "question.hpp"
#include "search_part.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace ulsp::analysis::search {
namespace {

constexpr std::size_t kMaxPrefixCandidates = 64;
constexpr std::size_t kMaxTypoCandidates = 300;
constexpr std::size_t kMaxBm25Candidates = 200;

// `geo::Circle::area`, `App#run`, `Shop\Cart` -> `geo.circle.area`, `app.run`, `shop.cart`.
std::string dotted(std::string_view qualified) {
    std::string out;
    for (const char c : qualified) {
        if (c == ':' || c == '#' || c == '.' || c == '\\') {
            if (!out.empty() && out.back() != '.') {
                out += '.';
            }
        } else {
            out += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
    }
    return out;
}

/// What a saved search starts with: the rows its table had, and the live ones.
struct SavedHeader {
    index::Row rows = 0;
    std::size_t live = 0;
};

/// The header, checked against `table`: the table it was saved for, or a later version.
SavedHeader saved_header(BytesIn& in, const index::SymbolTable& table) {
    const auto rows = in.pod<std::uint64_t>();
    const auto live = in.pod<std::uint64_t>();
    if (rows > table.size() || live > rows) {
        in.fail("saved for a table of " + std::to_string(rows) + " rows, " + std::to_string(live) +
                " of them live; this one has " + std::to_string(table.size()));
    }
    return {static_cast<index::Row>(rows), static_cast<std::size_t>(live)};
}

/// Every live row has one name: with fewer, a lookup would find nothing and call it an answer.
void load_names(PrefixIndex& names, BytesIn& in, const SavedHeader& header) {
    names.load(in, header.rows);
    if (names.size() != header.live) {
        in.fail(std::to_string(names.size()) + " names saved for " + std::to_string(header.live) +
                " symbols");
    }
}

void keep_best(FlatMap<index::Row, Named>& m, index::Row r, const Named& named) {
    auto [it, inserted] = m.try_emplace(r, named);
    if (!inserted && it->second < named) {
        it->second = named;
    }
}

/// The tier (rank::in_tier) of what is held `how`, and of what is not where the query says.
/// Two lower then: the very name elsewhere is worth what only starts with it here.
unsigned tier(Match how, bool elsewhere = false) {
    const auto held = static_cast<unsigned>(how);
    return elsewhere ? held - std::min(held, 2U) : held;
}

/// Of `background tasks`: a member of a Tasks, a function in background_tasks.py. No word is
/// in its own name, and what holds it and its comment do not have both.
bool beside_topic(const ParsedQuery& q, const Question::Answer& answer) {
    return q.topic && !answer.named && answer.words < 2;
}

/// How much a definition does, for a question of what happens: a field keeps what others
/// do, and a function of one line mostly hands it out or counts it.
float doing(const index::SymbolTable& table, index::Row row) {
    constexpr float keeps = 0.6F;
    constexpr float hands_out = 0.8F;
    constexpr std::uint32_t one_line_body = 2; // `{`, the line, `}`: from first to last
    const auto kind = table.kind[row];
    if (kind == graph::NodeKind::field || kind == graph::NodeKind::variable) {
        return keeps;
    }
    const auto def = graph::def_kind(kind);
    const bool runs = def && extract::callable(*def);
    return runs && table.end_line[row] - table.start_line[row] <= one_line_body ? hands_out : 1.0F;
}
} // namespace

index::Row SymbolSearch::rows_of(const Part& index) noexcept {
    return index.end;
}

index::Row SymbolSearch::saved_rows(const index::SymbolTable& table, std::string_view saved) {
    BytesIn in(saved, "search::SymbolSearch");
    return saved_header(in, table).rows;
}

std::size_t SymbolSearch::added_rows() const noexcept {
    return added_ == nullptr ? 0 : added_->rows;
}

SymbolSearch::Shared SymbolSearch::build(const index::SymbolTable& table, index::Row first) {
    auto part = std::make_shared<Part>();
    part->first = first;
    part->end = static_cast<index::Row>(table.size());
    index::DocReader docs(table);
    for (index::Row r = first; r < part->end; ++r) {
        if (!table.live(r)) {
            continue;
        }
        ++part->rows;
        part->trigrams.add(r - first, table.name(r));
        part->prefix.add(r - first, table.name(r));
        part->bm25.add(r - first, {.name = table.name(r),
                                   .qualified_name = table.qualified_name(r),
                                   .path = table.path(r),
                                   .doc_head = docs.of(r)});
    }
    part->trigrams.finish();
    part->prefix.finish();
    part->bm25.finish();
    return part;
}

SymbolSearch::Shared SymbolSearch::load(const index::SymbolTable& table, std::string_view saved) {
    BytesIn in(saved, "search::SymbolSearch");
    const SavedHeader header = saved_header(in, table);
    auto part = std::make_shared<Part>();
    part->end = header.rows;
    part->rows = header.live;
    part->trigrams.load(in, header.rows);
    load_names(part->prefix, in, header);
    part->bm25.load(in, header.rows);
    in.expect_done();
    return part;
}

SymbolSearch::SymbolSearch(const index::SymbolTable& table)
    : table_(table), base_(build(table, 0)) {}

SymbolSearch::SymbolSearch(const index::SymbolTable& table, Shared earlier)
    : table_(table), base_(std::move(earlier)) {
    if (base_ == nullptr || base_->end > table.size()) {
        throw core::InvariantError("search::SymbolSearch",
                                   "a table of " + std::to_string(table.size()) +
                                       " rows is no later version of the one indexed",
                                   "share a search within one lineage of the read model");
    }
    add_rest();
}

SymbolSearch::SymbolSearch(const index::SymbolTable& table, std::string_view saved)
    : table_(table), base_(load(table, saved)) {
    add_rest();
}

void SymbolSearch::add_rest() {
    std::size_t live = 0;
    for (auto r = base_->end; r < table_.size(); ++r) {
        live += table_.live(r) ? 1U : 0U;
    }
    if (live > max_added) {
        base_ = build(table_, 0);
    } else if (live != 0) {
        added_ = build(table_, base_->end);
    }
}

SymbolSearch::SavedNames SymbolSearch::saved_names(const index::SymbolTable& table,
                                                   std::string_view saved) {
    BytesIn in(saved, "search::SymbolSearch");
    const SavedHeader header = saved_header(in, table);
    TrigramIndex::skip(in);
    SavedNames out;
    out.rows = header.rows;
    load_names(out.names, in, header);
    return out;
}

std::string SymbolSearch::save(const index::SymbolTable& table) {
    const auto all = build(table, 0);
    BytesOut out;
    out.pod(static_cast<std::uint64_t>(all->end));
    out.pod(static_cast<std::uint64_t>(all->rows));
    all->trigrams.save(out);
    all->prefix.save(out);
    all->bm25.save(out);
    return out.take();
}

std::vector<index::Row> SymbolSearch::exact(std::string_view name) const {
    std::vector<index::Row> out;
    each_part([&](const Part& part) {
        for (const auto r : part.prefix.exact(name)) {
            if (table_.live(part.first + r)) {
                out.push_back(part.first + r);
            }
        }
    });
    return out;
}

void SymbolSearch::near_names(
    std::string_view name, std::size_t edits,
    const std::function<void(index::Row row, std::size_t edits)>& found) const {
    each_part([&](const Part& part) {
        part.prefix.near_names(name, edits, [&](std::uint32_t r, std::size_t d) {
            if (table_.live(part.first + r)) {
                found(part.first + r, d);
            }
        });
    });
}

void SymbolSearch::name_candidates(std::string_view token, bool whole, bool asked,
                                   FlatMap<index::Row, Named>& out) const {
    if (const auto special = cpp_special_name(token); special && special->leaf == token) {
        for (const auto row : exact(token)) {
            if (table_.language(row) == "cpp" && table_.name(row) == token) {
                keep_best(out, row, {1.0F, asked ? Match::letters : Match::typed});
            }
        }
        return;
    }
    const FuzzyPattern pattern(token);
    const auto at_most = [&](std::size_t cap) { return whole ? table_.size() : cap; };
    std::size_t strong = 0;
    auto consider = [&](index::Row r, float s, Match how) {
        if (table_.live(r)) {
            strong += s >= 0.5F ? 1 : 0;
            keep_best(out, r, {s, asked ? Match::letters : how});
        }
    };
    const auto norm = normalize(token);
    each_part([&](const Part& part) {
        for (const auto r : part.prefix.exact(token)) {
            const auto row = part.first + r;
            consider(row, 1.0F, table_.name(row) == token ? Match::typed : Match::same);
        }
        for (const auto r : part.prefix.prefix(token, at_most(kMaxPrefixCandidates))) {
            const auto row = part.first + r;
            const auto found = pattern.match(table_.name(row));
            consider(row, found ? found->score : 0.9F,
                     std::max(found ? found->how : Match::letters, Match::start));
        }
        if (norm.size() >= 2) {
            for (const auto r : part.trigrams.all_of(token, at_most(kMaxFuzzyCandidates))) {
                const auto row = part.first + r;
                if (const auto found = pattern.match(table_.name(row))) {
                    consider(row, found->score, found->how);
                }
            }
        }
    });
    if (strong > 0 || norm.size() < 4) {
        return; // the name matched as typed: no typo to forgive
    }
    // Typo fallback: a typo breaks up to three trigrams, so ask for a third.
    const auto trigrams = norm.size() - 2;
    // One edit breaks at most four trigrams (a transposition touches two
    // characters); long tokens forgive two edits (fuzzy::typo_match).
    const std::size_t broken = norm.size() >= 8 ? 8 : 4;
    const auto min_shared = trigrams > broken ? trigrams - broken : std::size_t{1};
    each_part([&](const Part& part) {
        for (const auto r : part.trigrams.some_of(token, min_shared, part.end - part.first,
                                                  at_most(kMaxTypoCandidates))) {
            const auto row = part.first + r;
            if (const auto s = pattern.typo(table_.name(row))) {
                consider(row, *s, Match::letters);
            }
        }
    });
}

// A word of the question no name has is a typo, or a fuzzy fragment of one.
void SymbolSearch::question_candidates(const ParsedQuery& q, Question& question,
                                       const std::function<bool(index::Row)>& only,
                                       FlatMap<index::Row, Named>& out) const {
    const std::size_t most = only ? table_.size() : kMaxFuzzyCandidates;
    const auto each_named = [&](std::string_view asked, auto&& fn) {
        each_part([&](const Part& part) {
            for (const auto r : part.trigrams.all_of(asked, most)) {
                if (table_.live(part.first + r)) {
                    fn(part.first + r);
                }
            }
        });
    };
    FlatMap<index::Row, float> found;
    for (const auto& asked : question.roots()) {
        each_named(asked, [&](index::Row row) { found.try_emplace(row, 0.0F); });
    }
    // By word: the rows a typo of it reaches, and how well.
    for (const auto& word : q.words) {
        const auto parts = split_identifier(word);
        bool known = parts.empty();
        for (const auto& part : parts) {
            each_named(root(stem(part)), [&](index::Row) { known = true; });
        }
        if (known) {
            continue;
        }
        FlatMap<index::Row, Named> close;
        name_candidates(word, only != nullptr, true, close);
        const float share = question.share(root(stem(parts.front())));
        for (const auto& [row, named] : close) {
            found.try_emplace(row, 0.0F).first->second += share * named.score();
        }
    }
    for (const auto& [row, close] : found) {
        if (only && !only(row)) {
            continue;
        }
        const auto answer = question.answer(row);
        if (close == 0.0F && beside_topic(q, answer)) {
            continue;
        }
        const float covered = std::min(answer.covered + close, 1.0F);
        keep_best(out, row, {covered * covered, Match::letters});
    }
}

std::vector<Hit> SymbolSearch::search(std::string_view query, const SearchOptions& options) const {
    if (options.limit == 0) {
        return {};
    }
    const auto q = read(query);
    const auto asked = q.names.size() == 1 ? cpp_special_name(q.names.front()) : std::nullopt;
    const bool special = !q.question && asked && asked->leaf == q.names.front();
    const auto& only = options.only;
    auto joined_rows = special ? std::vector<Joined>{} : joined(q, options.lower);
    FlatMap<index::Row, Named> names;
    std::array<Bm25Index::Part, 2> parts;
    std::size_t used = 0;
    each_part([&](const Part& part) { parts.at(used++) = {&part.bm25, part.first}; });
    const auto texts = std::span<const Bm25Index::Part>(parts).first(used);
    std::optional<Question> question;
    if (q.question && !q.terms.empty()) {
        question.emplace(query, q.terms, texts, table_);
    }
    for (const auto& token : q.names) {
        // In a question a plain word is one of the things asked for, below.
        if (!question || std::ranges::find(q.words, token) == q.words.end()) {
            name_candidates(token, only != nullptr, question.has_value(), names);
        }
    }
    if (!special && !question && names.empty() && joined_rows.empty() && q.terms.size() >= 2 &&
        !table_.has_path_with(q.path)) {
        question.emplace(query, q.terms, texts, table_);
    }
    if (question) {
        question_candidates(q, *question, only, names);
    } else {
        for (const auto& [r, whole] : joined_rows) {
            keep_best(names, r, {1.0F, Match::same});
        }
    }
    const bool strong = std::ranges::any_of(names, [&](const auto& e) {
        return e.second.score() >= 0.5F && !index::beside_code(table_, e.first);
    });
    std::vector<index::Row> named_rows;
    named_rows.reserve(names.size());
    for (const auto& [r, held] : names) {
        named_rows.push_back(r);
    }
    Bm25Index::Scores bm;
    if (!special && (question || !strong)) {
        bm = Bm25Index::score(texts, q.terms, kMaxBm25Candidates, named_rows, only);
    }
    const auto written = special && !q.qualified.empty() ? std::string_view(q.qualified.front())
                                                         : std::string_view{};
    const bool global = written.starts_with("::");
    const auto owner_suffix =
        global || written.empty() ? std::string{} : "::" + std::string(written);
    const auto file_suffix = special && table_.rows_of(q.path).empty() ? "/" + q.path : "";
    std::vector<std::string> qualified;
    qualified.reserve(q.qualified.size());
    for (const auto& s : q.qualified) {
        qualified.push_back(dotted(s));
    }
    const std::size_t candidates = names.size() + bm.best.size();
    Best code(options.limit, candidates);
    Best beside(options.limit, candidates);
    Best stray(options.limit, candidates); // topic matches, when nothing else matches
    const float most_boost = (qualified.empty() ? 1.0F : 2.0F) * (q.path.empty() ? 1.0F : 2.0F);
    auto score_row = [&](Best& list, index::Row r, const Named& named, float bm25) {
        // The next tier bounds this candidate's score.
        if (!question && list.turns_away(static_cast<float>(tier(named.how()) + 1))) {
            return;
        }
        if (only && !only(r)) {
            return;
        }
        rank::Features f;
        f.name = bm25 > 0 && !question ? std::max(named.score(), rank::kNameFloor) : named.score();
        if (bm25 > 0 && bm.max > 0) {
            f.bm25 = bm25 / bm.max;
        }
        f.pagerank = table_.pr_score[r];
        f.symbol_count = static_cast<std::uint32_t>(table_.size());
        const auto placed = [&](float score, bool elsewhere) {
            return question ? score : rank::in_tier(tier(named.how(), elsewhere), score);
        };
        const float ceiling = placed(rank::score_ceiling(f.name, f.bm25, f.pagerank, f.symbol_count,
                                                         !options.focus_path.empty()) *
                                         most_boost,
                                     false);
        if (list.turns_away(ceiling)) {
            return;
        }
        f.proximity = rank::proximity(options.focus_path, table_.path(r));
        f.kind = table_.kind[r];
        const Place at = place(q, r, question.has_value(), options.lower);
        f.penalty = at.penalty;
        if (question) {
            f.penalty *= doing(table_, r);
        }
        float boost = 1.0F;
        bool elsewhere = false;
        if (special && !written.empty()) {
            const auto stored = table_.qualified_name(r);
            if (stored != (global ? written.substr(2) : written) &&
                (global || !stored.ends_with(owner_suffix))) {
                return;
            }
            boost *= 2.0F;
        } else if (!qualified.empty()) {
            const auto qn = dotted(table_.qualified_name(r));
            const bool match = std::ranges::any_of(
                qualified, [&](const std::string& s) { return qn == s || qn.ends_with("." + s); });
            boost *= match ? 2.0F : 0.6F;
            elsewhere = !match;
        }
        if (!q.path.empty()) {
            const auto path = table_.path(r);
            if (special && path != q.path &&
                (file_suffix.empty() || !path.ends_with(file_suffix))) {
                return;
            }
            const bool match = special || path.find(q.path) != path.npos;
            boost *= match ? 2.0F : 0.4F;
            elsewhere = elsewhere || !match;
        }
        const float score = rank::score(f) * boost;
        if (score <= 0) {
            return;
        }
        const Hit hit{r, placed(score, elsewhere)};
        if (hit.score > ceiling) {
            throw core::InvariantError(
                "search::SymbolSearch::search",
                "row " + std::to_string(r) + " scores " + std::to_string(hit.score) +
                    ", above its ceiling " + std::to_string(ceiling),
                "rank::score_ceiling must bound rank::score: change them together");
        }
        const bool aside = at.unasked && index::beside_code(table_, r);
        (aside && &list != &stray ? beside : list).add(hit);
    };
    std::size_t at = 0;
    for (const auto& [r, held] : names) {
        score_row(code, r, held, bm.of.empty() ? 0.0F : bm.of[at]);
        ++at;
    }
    for (const auto& hit : bm.best) {
        if (table_.live(hit.row) && !names.contains(hit.row)) {
            const auto answer = question ? question->answer(hit.row) : Question::Answer{};
            score_row(beside_topic(q, answer) ? stray : code, hit.row,
                      {answer.covered * answer.covered, Match::letters}, hit.score);
        }
    }
    const bool only_stray = code.empty() && beside.empty();
    const auto counts =
        question ? std::nullopt : std::optional(rank::in_tier(tier(Match::word), 0));
    auto hits = code_first(std::move(only_stray ? stray : code).sorted(),
                           std::move(beside).sorted(), counts);
    std::erase_if(joined_rows, [&](const Joined& j) { return only && !only(j.row); });
    lead(joined_rows, hits);
    if (hits.size() > options.limit) {
        hits.resize(options.limit);
    }
    return hits;
}
} // namespace ulsp::analysis::search
