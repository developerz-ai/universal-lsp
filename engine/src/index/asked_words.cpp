#include "index/asked_words.hpp"

namespace ulsp::indexer {
namespace {

using analysis::extract::name_byte;

/// The longest run of name bytes in `name`. Wherever the name is written, that run is a whole word
/// of the text: another byte ends it inside the name, and no name byte may touch the name itself.
std::string_view longest_word(std::string_view name) {
    std::string_view longest;
    for (std::size_t i = 0; i < name.size();) {
        const std::size_t begin = i;
        while (i < name.size() && name_byte(name[i])) {
            ++i;
        }
        if (i - begin > longest.size()) {
            longest = name.substr(begin, i - begin);
        }
        ++i;
    }
    return longest;
}

} // namespace

AskedWords::AskedWords(std::span<const std::string_view> names)
    : names_(names.begin(), names.end()) {
    constexpr std::size_t few = 4;
    for (std::size_t n = 0; n < names_.size(); ++n) {
        const auto word = longest_word(names_[n]);
        if (names_.size() <= few || word.empty()) {
            searched_.push_back(n);
        } else {
            words_[word].push_back({n, static_cast<std::size_t>(word.data() - names_[n].data())});
        }
    }
}

} // namespace ulsp::indexer
