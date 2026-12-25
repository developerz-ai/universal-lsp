#include "question.hpp"

#include "analysis/index/beside_code.hpp"
#include "analysis/index/vendored.hpp"
#include "analysis/search/query_parse.hpp"

#include <algorithm>
#include <array>
#include <ranges>

namespace ulsp::analysis::search {
namespace {

// What each place a word is found in is worth: the name is what a definition is,
// the rest where it stands.
constexpr float kHolder = 0.6F;
constexpr float kDoc = 0.45F;
constexpr float kTold = 0.9F; // the same, of a comment that has the whole question
constexpr float kPath = 0.4F;
// A name that says nothing but what was asked beats one that says more.
constexpr float kPrecision = 0.3F;

std::vector<std::string> words(std::string_view text) {
    auto out = split_identifier(text);
    for (auto& w : out) {
        w = root(stem(w));
    }
    return out;
}

float best_match(std::string_view asked, const std::vector<std::string>& in) {
    float best = 0;
    for (const auto& w : in) {
        best = std::max(best, same_word(asked, w));
    }
    return best;
}

/// Words that say how much, stemmed. Few definitions have one in their name, so rarity takes it
/// for the point of the question: `too many files` is about files, and yet it may be
/// `TooManyFiles` that is meant.
bool of_degree(std::string_view term) {
    constexpr std::array<std::string_view, 12> degree{
        "too", "mani", "much", "veri", "few", "more", "most", "all", "ani", "each", "not", "onli"};
    return std::ranges::find(degree, term) != degree.end();
}

std::string_view without_extension(std::string_view path) {
    const auto dot = path.rfind('.');
    return dot == std::string_view::npos ? path : path.substr(0, dot);
}

} // namespace

std::string root(std::string_view stemmed) {
    std::string out(stemmed);
    const auto n = out.size();
    if (n > 3 && out[n - 1] == out[n - 2] &&
        std::string_view("bdgmnprt").find(out[n - 1]) != std::string_view::npos) {
        out.pop_back();
    }
    return out;
}

float same_word(std::string_view asked, std::string_view word) noexcept {
    if (asked == word) {
        return 1.0F;
    }
    const auto [shorter, longer] =
        asked.size() < word.size() ? std::pair{asked, word} : std::pair{word, asked};
    constexpr std::size_t shortest = 4; // `for` starts `format`
    if (shorter.size() < shortest || !longer.starts_with(shorter)) {
        return 0.0F;
    }
    return 0.5F + 0.4F * static_cast<float>(shorter.size()) / static_cast<float>(longer.size());
}

std::vector<std::pair<std::string, std::size_t>> listed(std::string_view query) {
    constexpr std::size_t least = 3;        // `open, close` are two things
    constexpr std::size_t words_of_one = 2; // `Cloudflare Workers`
    using Item = std::vector<std::string_view>;
    std::vector<std::pair<std::string, std::size_t>> out;
    std::vector<Item> items(1);
    bool comma = false;
    const auto end_list = [&] {
        std::erase_if(items, [](const Item& item) { return item.empty(); });
        const auto one = [](const Item& item) { return item.size() <= words_of_one; };
        // The sentence goes on before the first and after the last.
        if (comma && items.size() >= least &&
            std::ranges::all_of(items | std::views::drop(1) | std::views::take(items.size() - 2),
                                one)) {
            if (!one(items.front())) {
                items.front() = {items.front().back()};
            }
            if (!one(items.back())) {
                items.back() = {items.back().front()};
            }
            for (const auto word : items | std::views::join) {
                for (const auto& part : split_identifier(word)) {
                    out.emplace_back(stem(part), items.size());
                }
            }
        }
        items.assign(1, {});
        comma = false;
    };
    for (std::size_t at = 0; at < query.size();) {
        const auto end = std::min(query.find_first_of(" \t\n,;?()", at), query.size());
        auto word = query.substr(at, end - at);
        const bool ends = word.ends_with(':') || word.ends_with('.'); // `runtimes: Node, Deno`
        word = word.substr(0, word.size() - (ends ? 1 : 0));
        if (word == "or" || word == "and") {
            items.emplace_back();
        } else if (!word.empty()) {
            items.back().push_back(word);
        }
        const char after = end < query.size() ? query[end] : ' ';
        if (after == ',') {
            comma = true;
            items.emplace_back();
        } else if (ends || (after != ' ' && after != '\t' && after != '\n')) {
            end_list();
        }
        at = end + 1;
    }
    end_list();
    return out;
}

Question::Question(std::string_view query, const std::vector<std::string>& terms,
                   std::span<const Bm25Index::Part> index, const index::SymbolTable& table)
    : table_(table), docs_(table) {
    float total = 0;
    const auto examples = listed(query);
    for (const auto& term : terms) {
        std::string r = root(term);
        if (std::ranges::find(roots_, r) == roots_.end()) {
            roots_.push_back(std::move(r));
            constexpr float little = 0.25F;
            const auto item =
                std::ranges::find(examples, term, &std::pair<std::string, std::size_t>::first);
            const float of_list =
                item == examples.end() ? 1.0F : 1.0F / static_cast<float>(item->second);
            weights_.push_back(Bm25Index::rarity(index, term) * of_list *
                               (of_degree(term) ? little : 1.0F));
            total += weights_.back();
        }
    }
    for (float& w : weights_) {
        w /= total;
    }
}

float Question::share(std::string_view asked) const noexcept {
    const auto at = std::ranges::find(roots_, asked);
    return at == roots_.end() ? 0.0F : weights_[static_cast<std::size_t>(at - roots_.begin())];
}

Question::Answer Question::answer(index::Row row) {
    const auto name = words(table_.name(row));
    const auto qualified = table_.qualified_name(row);
    const auto holder = words(qualified.substr(
        0, qualified.size() - std::min(qualified.size(), table_.name(row).size())));
    const auto doc = words(docs_.of(row));
    if (path_ != table_.path(row)) {
        path_ = table_.path(row);
        path_words_ = words(without_extension(path_));
    }
    // The part of the question its doc comment has, when that is more than one word.
    float told = 0;
    std::size_t told_words = 0;
    in_doc_.assign(roots_.size(), 0.0F);
    for (std::size_t i = 0; i < roots_.size() && !doc.empty(); ++i) {
        in_doc_[i] = best_match(roots_[i], doc);
        told += weights_[i] * in_doc_[i];
        told_words += in_doc_[i] > 0 ? 1U : 0U;
    }
    told = told_words > 1 ? told : 0.0F;
    const float by_doc = kDoc + (kTold - kDoc) * told;
    Answer out;
    for (std::size_t i = 0; i < roots_.size(); ++i) {
        const float in_name = best_match(roots_[i], name);
        const float missed = (1.0F - in_name) * (1.0F - kHolder * best_match(roots_[i], holder)) *
                             (1.0F - by_doc * in_doc_[i]);
        out.named = out.named || in_name > 0;
        out.words += missed < 1.0F ? 1U : 0U;
        out.covered +=
            weights_[i] * (1.0F - missed * (1.0F - kPath * best_match(roots_[i], path_words_)));
    }
    float precision = 0;
    if (out.named) {
        const auto asked = std::ranges::count_if(name, [&](const std::string& w) {
            return std::ranges::any_of(roots_, [&](const auto& r) { return same_word(r, w) > 0; });
        });
        precision = static_cast<float>(asked) / static_cast<float>(name.size());
    }
    out.covered *= 1.0F - kPrecision + kPrecision * std::max(precision, told);
    return out;
}

bool names_file(const std::vector<std::string>& terms, const index::SymbolTable& table,
                index::Row row) {
    const auto path = table.path(row);
    const auto slash = path.rfind('/');
    if (index::in_document(table, row)) {
        // `docs/authentication.md` is not named by a question about authentication.
        return std::ranges::any_of(terms, [&](const std::string& term) {
            return term == stem("documentation") || term == "doc" || term == table.language(row);
        });
    }
    if (terms.size() < 2) {
        return false; // `authentication`: the topic, not `config/authentication.yml`
    }
    auto of_file = words((table.flags[row] & index::symbol_flags::vendored) != 0
                             ? index::vendored_directory(path)
                             : path.substr(slash == std::string_view::npos ? 0 : slash + 1));
    of_file.push_back(root(stem(table.language(row))));
    return std::ranges::any_of(terms, [&](const std::string& term) {
        return std::ranges::find(of_file, root(term)) != of_file.end();
    });
}

} // namespace ulsp::analysis::search
