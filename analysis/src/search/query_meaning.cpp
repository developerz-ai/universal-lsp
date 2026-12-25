// What a query means in this index, before anything is ranked: whether its words are names
// or a topic, the name they spell when joined, and which of them nothing here has.
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/rank/score.hpp"
#include "question.hpp"
#include "search_part.hpp"

#include <algorithm>
#include <ranges>
#include <span>
#include <string>
#include <utility>

namespace ulsp::analysis::search {
namespace {

/// Code of the tests or of someone else.
constexpr auto kElsewhere = index::symbol_flags::test | index::symbol_flags::vendored;

/// A type, a module or something that runs: what two words of a question may name, where
/// a field or a variable called like them is chance.
bool type_or_function(graph::NodeKind kind) {
    const auto def = graph::def_kind(kind);
    return def && !extract::holds_value(*def) && *def != extract::DefKind::section;
}

/// `asked`, normalized, is in `name` from one of its words on: `authent` and `errorhand` of
/// AuthenticationErrorHandler, not `then`.
bool begins_at_a_word(std::string_view name, std::string_view asked) {
    const auto whole = normalize(name);
    std::size_t at = 0;
    for (const auto& word : split_identifier(name)) {
        if (std::string_view(whole).substr(at).starts_with(asked)) {
            return true;
        }
        at += word.size();
    }
    return false;
}

} // namespace

bool SymbolSearch::names_code(std::string_view name) const {
    return std::ranges::any_of(exact(name), [&](index::Row r) {
        return !index::beside_code(table_, r) && type_or_function(table_.kind[r]);
    });
}

bool SymbolSearch::mentions(std::string_view stemmed) const {
    bool found = false;
    each_part([&](const Part& part) {
        const Bm25Index::Part text{&part.bm25, part.first};
        found = found || Bm25Index::holds(std::span(&text, 1), stemmed) ||
                Bm25Index::holds(std::span(&text, 1), root(stemmed)); // `dropped`, of `drops`
    });
    return found && stemmed.size() >= 2;
}

ParsedQuery SymbolSearch::read(std::string_view query) const {
    auto q = parse_query(query);
    const auto lower_case = [](std::string_view word) {
        return std::ranges::none_of(word, [](char c) { return c >= 'A' && c <= 'Z'; });
    };
    if (!q.question && q.words.size() >= 2 && q.words.size() == q.names.size() && q.path.empty() &&
        std::ranges::all_of(q.words, lower_case)) {
        q.topic = std::ranges::any_of(q.words, [&](const auto& w) { return mentions(stem(w)); }) &&
                  !std::ranges::all_of(q.words, [&](const auto& w) { return names_code(w); });
        q.question = q.topic;
    }
    return q;
}

std::vector<SymbolSearch::Joined> SymbolSearch::joined(const ParsedQuery& query) const {
    constexpr std::size_t most = 8;
    std::vector<Joined> out;
    for (const auto& [name, whole] : query.joined) {
        auto rows = exact(name);
        std::erase_if(rows, [&](index::Row r) {
            return index::beside_code(table_, r) || (table_.flags[r] & kElsewhere) != 0 ||
                   (!whole && !type_or_function(table_.kind[r])) ||
                   std::ranges::find(out, r, &Joined::row) != out.end();
        });
        std::ranges::sort(rows, {}, [&](index::Row r) {
            rank::Features f;
            f.name = 1.0F;
            f.kind = table_.kind[r];
            f.pagerank = table_.pr_score[r];
            f.symbol_count = static_cast<std::uint32_t>(table_.size());
            return std::pair(-rank::score(f), r);
        });
        for (const auto r : rows | std::views::take(most - out.size())) {
            out.push_back({r, whole});
        }
    }
    return out;
}

bool SymbolSearch::known(std::string_view token) const {
    constexpr std::size_t shortest_part = 4; // `ips` begins too many
    constexpr std::size_t shortest_typo = 6; // `asdf` is a letter from too much
    const auto norm = normalize(token);
    if (norm.size() < 2) { // `a` is a word; only the very name of a type or function is meant
        return std::ranges::any_of(exact(token), [&](index::Row r) {
            return table_.name(r) == token && (table_.flags[r] & kElsewhere) == 0 &&
                   type_or_function(table_.kind[r]);
        });
    }
    if (!exact(token).empty()) {
        return true;
    }
    if (norm.size() >= shortest_part) {
        bool begins_one = false;
        each_part([&](const Part& part) {
            for (const auto r : part.trigrams.all_of(norm, kMaxFuzzyCandidates)) {
                const auto row = part.first + r;
                begins_one =
                    begins_one || (table_.live(row) && begins_at_a_word(table_.name(row), norm));
            }
        });
        if (begins_one) {
            return true;
        }
    }
    if (norm.size() < shortest_typo) {
        return false;
    }
    FlatMap<index::Row, Named> close;
    name_candidates(token, false, true, close);
    return !close.empty();
}

SymbolSearch::Unknown SymbolSearch::unknown(const ParsedQuery& query) const {
    Unknown out;
    for (const auto& token : query.names) {
        // `the of`: every text says that. A word left out of the terms is a name or nothing.
        const auto words = split_identifier(token);
        const bool said = std::ranges::any_of(words, [&](const auto& w) {
            const auto term = stem(w);
            return std::ranges::find(query.terms, term) != query.terms.end() && mentions(term);
        });
        if (!said && !known(token)) {
            out.words.push_back(token);
        }
    }
    out.all = out.words.size() == query.names.size() &&
              std::ranges::none_of(query.terms, [&](const auto& t) { return mentions(t); });
    return out;
}

} // namespace ulsp::analysis::search
