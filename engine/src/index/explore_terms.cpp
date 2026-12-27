// The words of an `explore` query taken apart: what is a handle, a path, a qualified name or a
// name, without the English around them.
#include "index/explore_terms.hpp"

#include "analysis/extract/operator_names.hpp"
#include "engine/index/explore_rank.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <set>
#include <utility>

namespace ulsp::indexer {
namespace {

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

/// `Till#run`, as Ruby and Java write a method; `#12` and `todo#12` are none, nor is one of a
/// file (`src/till.rb:Till#run`), whose words say nothing alone.
bool names_a_method(std::string_view t) {
    const auto hash = t.find('#');
    return hash != std::string_view::npos && hash != 0 && hash + 1 < t.size() &&
           t.find('/') == std::string_view::npos &&
           t.find_first_of("#-", hash + 1) == std::string_view::npos &&
           t.substr(0, hash).find('-') == std::string_view::npos &&
           std::isdigit(static_cast<unsigned char>(t[hash + 1])) == 0;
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
    if (names_a_method(t)) {
        out.push_back({QueryTerm::Kind::qualified, std::string(t)});
        return;
    }
    if (t.find_first_of("-#") != std::string_view::npos) {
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

} // namespace

bool is_filler(std::string_view word) {
    std::string lower(word);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::find(filler.begin(), filler.end(), lower) != filler.end();
}

std::string_view path_part(std::string_view t) {
    const auto slash = t.rfind('/');
    return t.substr(0, t.find(':', slash == std::string_view::npos ? 0 : slash));
}

bool written_as_code(std::string_view term) {
    const auto asked = analysis::extract::asked_operator(term);
    return (asked && !asked->maybe_words) ||
           std::any_of(term.begin() + 1, term.end(),
                       [](char c) { return std::isupper(static_cast<unsigned char>(c)) != 0; }) ||
           std::any_of(term.begin(), term.end(), [](char c) {
               return c == '_' || c == '$' || std::isdigit(static_cast<unsigned char>(c)) != 0;
           });
}

std::vector<QueryTerm> query_terms(std::string_view query) {
    std::vector<QueryTerm> raw;
    std::size_t i = 0;
    while (i < query.size()) {
        const std::size_t start = i;
        if (const auto asked = analysis::extract::asked_operator(query.substr(start));
            asked && (!asked->bare || start == 0)) {
            const bool alone = asked->owner.empty() && asked->file.empty();
            raw.push_back(alone ? QueryTerm{QueryTerm::Kind::name, asked->name}
                                : QueryTerm{QueryTerm::Kind::qualified,
                                            std::string(query.substr(start, asked->size))});
            i += asked->size;
            continue;
        }
        while (i < query.size() && term_char(query[i])) {
            ++i;
        }
        if (i > start) {
            classify(query.substr(start, i - start), raw);
        } else {
            ++i;
        }
    }
    // Of a query of one word, `let!` or `empty?`, the mark is part of the name.
    if (raw.size() == 1 && raw.front().kind == QueryTerm::Kind::name &&
        !analysis::extract::asked_operator(raw.front().text)) {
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

std::vector<QueryTerm> methods_or_words(const IndexSnapshot& snap, std::vector<QueryTerm> terms) {
    std::vector<QueryTerm> out;
    for (auto& term : terms) {
        if (const auto asked = analysis::extract::asked_operator(term.text);
            asked && asked->maybe_words && resolve_symbol(snap, term.text).empty()) {
            const std::string_view words = term.text; // `operator precedence`
            classify(words.substr(0, words.find(' ')), out);
            classify(words.substr(words.rfind(' ') + 1), out);
            continue;
        }
        if (term.kind != QueryTerm::Kind::qualified || !names_a_method(term.text) ||
            !resolve_symbol(snap, term.text).empty()) {
            out.push_back(std::move(term));
            continue;
        }
        const auto mark = term.text.find('#');
        classify(std::string_view(term.text).substr(0, mark), out);
        classify(std::string_view(term.text).substr(mark + 1), out);
    }
    return out;
}

} // namespace ulsp::indexer
