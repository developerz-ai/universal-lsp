// Where a text writes the names a scan asks about. A few are searched for one by one. Of many,
// each word of the text is looked up once: a project has thousands of names that are no single
// word (`"editor.fontSize"`, `#timer`, `empty?`), and those are found by a word inside them.
#ifndef ULSP_ENGINE_SRC_INDEX_ASKED_WORDS_HPP
#define ULSP_ENGINE_SRC_INDEX_ASKED_WORDS_HPP

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/time_limit.hpp"
#include "index/name_syntax.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

class AskedWords {
public:
    /// The names must be different, none empty, and outlive this.
    explicit AskedWords(std::span<const std::string_view> names);

    /// Calls `fn(name, begin)`, a place in `names`, for each occurrence of a name that no other
    /// name byte touches. False when the time of the file ran out first.
    template <class Fn>
    bool in(std::string_view text, Fn&& fn) const {
        for (const std::size_t n : searched_) {
            if (analysis::parse::TimeLimit::reached()) {
                return false;
            }
            for (auto at = text.find(names_[n]); at != std::string_view::npos;
                 at = text.find(names_[n], at + 1)) {
                if (whole_word(text, at, at + names_[n].size())) {
                    fn(n, static_cast<std::uint32_t>(at));
                }
            }
        }
        if (words_.empty()) {
            return true;
        }
        for (std::size_t i = 0; i < text.size();) {
            if (!analysis::extract::name_byte(text[i])) {
                ++i;
                continue;
            }
            const std::size_t begin = i;
            while (i < text.size() && analysis::extract::name_byte(text[i])) {
                ++i;
            }
            const auto known = words_.find(text.substr(begin, i - begin));
            if (known == words_.end()) {
                continue;
            }
            for (const auto& [n, before] : known->second) {
                const auto name = names_[n];
                if (begin >= before && text.substr(begin - before).starts_with(name) &&
                    whole_word(text, begin - before, begin - before + name.size())) {
                    fn(n, static_cast<std::uint32_t>(begin - before));
                }
            }
        }
        return true;
    }

private:
    /// A name with the word in it, which begins `before` bytes into the name.
    struct Holder {
        std::size_t name = 0;
        std::size_t before = 0;
    };

    std::vector<std::string_view> names_;
    std::vector<std::size_t> searched_; // one by one: few in all, or a name without a word
    std::unordered_map<std::string_view, std::vector<Holder>> words_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ASKED_WORDS_HPP
