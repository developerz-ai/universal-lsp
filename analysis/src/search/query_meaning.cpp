// What a query means in this index, before anything is ranked: whether its words are names
// or a topic, the name they spell when joined, and which of them nothing here has.
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/rank/score.hpp"
#include "question.hpp"
#include "search_part.hpp"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::search {
namespace {

/// Code of the tests or of someone else.
constexpr auto kElsewhere = index::symbol_flags::test | index::symbol_flags::vendored;

/// A class or an id of a style sheet: how something looks, not what the code does.
bool selector(const index::SymbolTable& table, index::Row row) {
    const auto kind = table.kind[row];
    const auto language = table.language(row);
    return (kind == graph::NodeKind::class_ || kind == graph::NodeKind::constant) &&
           (language == "css" || language == "scss");
}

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

/// Whether the definition `name`, `qualified` with what is around it, is in the owner that was
/// asked for: `shop::Till::operator[]` in `Till`, whatever separator either is written with.
bool in_owner(std::string_view qualified, std::string_view name,
              const extract::AskedOperator& asked) {
    const auto segments = [](std::string_view path) {
        std::vector<std::string_view> out;
        while (!path.empty()) {
            const auto end = std::min(path.find_first_of(".:#\\"), path.size());
            if (end != 0) {
                out.push_back(path.substr(0, end));
            }
            path.remove_prefix(std::min(end + 1, path.size()));
        }
        return out;
    };
    const auto wanted = segments(asked.owner);
    const auto around = segments(qualified.substr(0, qualified.size() - name.size()));
    return wanted.size() <= around.size() && (!asked.rooted || wanted.size() == around.size()) &&
           std::equal(wanted.rbegin(), wanted.rend(), around.rbegin());
}

} // namespace

std::vector<index::Row> SymbolSearch::operators(std::string_view name) const {
    const auto key = extract::operator_key(name);
    std::vector<index::Row> out;
    for (const auto& lookup : extract::operator_lookups(name)) {
        std::ranges::copy_if(exact(lookup), std::back_inserter(out), [&](index::Row r) {
            return extract::operator_key(table_.name(r)) == key;
        });
    }
    return out;
}

void SymbolSearch::operator_candidates(const extract::AskedOperator& asked, bool whole,
                                       bool question, FlatMap<index::Row, Named>& out) const {
    const auto rows = operators(asked.name);
    for (const auto r : rows) {
        const auto name = table_.name(r);
        const auto how = !in_owner(table_.qualified_name(r), name, asked) ? Match::start
                         : name == asked.name                             ? Match::typed
                                                                          : Match::same;
        out.try_emplace(r, Named{1.0F, question ? Match::letters : how});
    }
    if (rows.empty() && extract::operator_lookups(asked.name).size() == 1) {
        name_candidates(asked.name, whole, question, out);
    }
}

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

bool SymbolSearch::by_chance(const ParsedQuery& query, std::string_view name) const {
    const auto rows = exact(name);
    return !query.tests && !rows.empty() && std::ranges::all_of(rows, [&](index::Row r) {
        return table_.name(r) != name && (table_.flags[r] & kElsewhere) != 0;
    });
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
    if (q.question) {
        for (const auto& name : q.names) {
            if (std::ranges::find(q.words, name) == q.words.end() && by_chance(q, name)) {
                q.words.push_back(name);
            }
        }
    }
    return q;
}

SymbolSearch::Place SymbolSearch::place(const ParsedQuery& query, index::Row row, bool question,
                                        const RankedLower& lower) const {
    Place out;
    const auto path = table_.path(row);
    const bool vendored = (table_.flags[row] & index::symbol_flags::vendored) != 0;
    if ((vendored || index::beside_code(table_, row) || (question && selector(table_, row))) &&
        query.path.empty() && !names_file(query.terms, table_, row)) {
        out.unasked = true;
        out.penalty = question ? rank::kBelow : rank::kBeside;
    } else if (!query.tests && (table_.flags[row] & index::symbol_flags::test) != 0) {
        out.penalty = question ? rank::kTestAnswer : rank::kBeside;
    }
    if (lower && lower(path) &&
        (query.path.empty() || path.find(query.path) == std::string_view::npos)) {
        out.lowered = true;
        out.penalty *= question ? rank::kLoweredAnswer : rank::kLowered;
    }
    return out;
}

void SymbolSearch::best_first(const ParsedQuery& query, std::vector<index::Row>& rows,
                              const RankedLower& lower) const {
    const auto key = [&](index::Row r) {
        const Place at = place(query, r, false, lower);
        rank::Features f;
        f.name = 1.0F;
        f.kind = table_.kind[r];
        f.pagerank = table_.pr_score[r];
        f.symbol_count = static_cast<std::uint32_t>(table_.size());
        f.penalty = at.penalty;
        // By place, not by row: a file saved again has other rows.
        return std::tuple(at.lowered, -rank::score(f), table_.path(r), table_.start_line[r]);
    };
    // Once a row, not once a comparison: a name may have thousands of them.
    std::vector<std::pair<decltype(key(0)), index::Row>> keyed;
    keyed.reserve(rows.size());
    for (const auto r : rows) {
        keyed.emplace_back(key(r), r);
    }
    std::ranges::sort(keyed, {}, [](const auto& each) -> const auto& { return each.first; });
    std::ranges::transform(keyed, rows.begin(), [](const auto& each) { return each.second; });
}

std::vector<SymbolSearch::Joined> SymbolSearch::joined(const ParsedQuery& query,
                                                       const RankedLower& lower) const {
    constexpr std::size_t most = 8;
    std::vector<Joined> out = routes(query, lower);
    if (out.size() > most) {
        out.resize(most);
    }
    for (const auto& [name, whole] : query.joined) {
        auto rows = exact(name);
        std::erase_if(rows, [&](index::Row r) {
            return index::beside_code(table_, r) || (table_.flags[r] & kElsewhere) != 0 ||
                   (!whole && !type_or_function(table_.kind[r])) ||
                   std::ranges::find(out, r, &Joined::row) != out.end();
        });
        best_first(query, rows, lower);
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
    for (const auto& asked : query.operators) {
        if (operators(asked.name).empty()) {
            out.words.push_back(asked.name);
        }
    }
    out.all = out.words.size() == query.names.size() + query.operators.size() &&
              std::ranges::none_of(query.terms, [&](const auto& t) { return mentions(t); });
    return out;
}

} // namespace ulsp::analysis::search
