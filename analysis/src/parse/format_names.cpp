#include "analysis/parse/format_names.hpp"

#include "analysis/extract/code_words.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::analysis::parse {

std::vector<FormatName> format_names(std::string_view text) {
    using extract::name_byte;
    std::vector<FormatName> out;
    const auto word_from = [&](std::size_t at) {
        auto end = at;
        while (end < text.size() && name_byte(text[end])) {
            ++end;
        }
        return text.substr(at, end - at);
    };
    const auto add = [&](std::string_view word, std::size_t at) {
        if (!word.empty() && (word.front() < '0' || word.front() > '9')) {
            out.push_back({word, static_cast<std::uint32_t>(at)});
        }
    };
    for (auto open = text.find('{'); open != std::string_view::npos; open = text.find('{', open)) {
        if (text.substr(open).starts_with("{{")) {
            open += 2;
            continue;
        }
        const auto close = text.find_first_of("{}", open + 1);
        if (close == std::string_view::npos || text[close] == '{') {
            open = close; // of no placeholder
            continue;
        }
        const auto first = std::min(text.find_first_not_of(" \t\r\n", open + 1), close);
        const auto name = word_from(first);
        const auto after = text.find_first_not_of(" \t\r\n", first + name.size());
        if (after != close && text[after] != ':') {
            open = close; // `{a.b}`, `{a + 1}`: none that Rust has
            continue;
        }
        add(name, first);
        // `{:>width$}`, `{:.digits$}`
        for (auto at = after; at < close;) {
            const auto word = word_from(at);
            if (!word.empty() && text[at + word.size()] == '$') {
                add(word, at);
            }
            at += std::max<std::size_t>(word.size(), 1);
        }
        open = close;
    }
    return out;
}

} // namespace ulsp::analysis::parse
