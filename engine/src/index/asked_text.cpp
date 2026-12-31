#include "index/asked_text.hpp"

#include "analysis/search/query_parse.hpp"
#include "index/explore_terms.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ulsp::indexer {
namespace {

void add(std::vector<std::string>& to, std::string what) {
    if (!what.empty() && std::ranges::find(to, what) == to.end()) {
        to.push_back(std::move(what));
    }
}

/// `tokio-rt-worker`, `callHierarchy/incomingCalls`, `app.timeout`: no word of a sentence.
bool joined_by_a_mark(std::string_view token) {
    const auto mark = token.find_first_of("-_/.:$@#");
    return mark != std::string_view::npos && mark != 0 && mark + 1 < token.size();
}

} // namespace

void add_stems(std::vector<std::string>& to, std::string_view text) {
    for (const auto& word : analysis::search::split_identifier(text)) {
        if (word.size() > 1 && !is_filler(word)) {
            add(to, analysis::search::stem(word));
        }
    }
}

AskedText asked_text(std::string_view query, std::span<const std::string> called, bool question) {
    constexpr std::size_t longest_phrase = 200;
    AskedText out;
    out.question = question;
    for (const char quote : {'"', '`'}) {
        for (auto from = query.find(quote); from != std::string_view::npos;) {
            const auto to = query.find(quote, from + 1);
            if (to == std::string_view::npos) {
                break;
            }
            const auto phrase = query.substr(from + 1, to - from - 1);
            if (phrase.find(' ') != std::string_view::npos && phrase.size() <= longest_phrase) {
                add(out.exact, std::string(phrase));
            }
            from = query.find(quote, to + 1);
        }
    }
    constexpr std::string_view spaces = " \t\r\n";
    constexpr std::string_view around = "\"'`.,;:!?()[]{}<>";
    while (!query.empty()) {
        auto token = query.substr(0, query.find_first_of(spaces));
        query.remove_prefix(std::min(token.size() + 1, query.size()));
        while (token.starts_with("./")) {
            token.remove_prefix(2);
        }
        const auto begin = token.find_first_not_of(around);
        if (begin == std::string_view::npos) {
            continue;
        }
        token = token.substr(begin, token.find_last_not_of(around) - begin + 1);
        if (const auto path = path_part(token);
            std::ranges::find(called, path) != called.end()) { // `a.py:open` asks for `open`
            token.remove_prefix(std::min(path.size() + 1, token.size()));
            token = token.find_first_not_of("0123456789:-") == std::string_view::npos
                        ? std::string_view{}
                        : token;
        }
        if (token.size() < 2 || is_filler(token)) {
            continue;
        }
        if (!question || written_as_code(token) || joined_by_a_mark(token)) {
            add(out.exact, std::string(token));
        } else {
            add_stems(out.words, token);
        }
    }
    return out;
}

} // namespace ulsp::indexer
