#include "global_paths.hpp"

#include "text_scan.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {

bool starts_global(std::string_view s, std::uint32_t at, GlobalPath how) {
    if (how == GlobalPath::none) {
        return false;
    }
    if (how == GlobalPath::after_space) {
        return ident_ending_at(s, at).empty() &&
               (at == 0 || std::string_view(")]}\"'").find(s[at - 1]) == std::string_view::npos);
    }
    const auto before = skip_back_lines(s, at);
    if (comment_between(s, before, at)) {
        return false; // `ns /**/ ::f()`
    }
    const auto word = ident_ending_at(s, before);
    if (word.empty()) {
        return before == 0 || (s[before - 1] != '>' && s[before - 1] != ')');
    }
    constexpr std::array keywords{
        std::string_view{"return"},    std::string_view{"case"},     std::string_view{"else"},
        std::string_view{"do"},        std::string_view{"throw"},    std::string_view{"new"},
        std::string_view{"co_return"}, std::string_view{"co_await"}, std::string_view{"co_yield"}};
    return before < at && std::ranges::find(keywords, word) != keywords.end();
}

} // namespace ulsp::analysis::extract::detail
