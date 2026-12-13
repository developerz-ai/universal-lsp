// Text helpers shared by history's parsers (history_parse.cpp) and its
// cache files (history.cpp). Private to engine/src/index.
#ifndef ULSP_ENGINE_SRC_INDEX_HISTORY_TEXT_HPP
#define ULSP_ENGINE_SRC_INDEX_HISTORY_TEXT_HPP

#include <algorithm>
#include <charconv>
#include <optional>
#include <string_view>
#include <system_error>

namespace ulsp::indexer::history_text {

/// Splits `text` into lines without their `\r\n` / `\n`.
template <class F>
void each_line(std::string_view text, F&& fn) {
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        fn(line);
    }
}

inline bool hex(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

template <class T>
std::optional<T> number(std::string_view s) {
    T n{};
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    if (ec != std::errc{} || end != s.data() + s.size()) {
        return std::nullopt;
    }
    return n;
}

} // namespace ulsp::indexer::history_text

#endif // ULSP_ENGINE_SRC_INDEX_HISTORY_TEXT_HPP
