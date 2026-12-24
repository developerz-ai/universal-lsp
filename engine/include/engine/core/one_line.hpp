// Text from a repository on one line of an answer. An agent reads the first word
// of a line ("status:", "next:"), a terminal obeys an escape sequence: a name or a
// message somebody else wrote must be able to start neither.
#ifndef ULSP_ENGINE_CORE_ONE_LINE_HPP
#define ULSP_ENGINE_CORE_ONE_LINE_HPP

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::core {

/// A C0 control character or DEL.
constexpr bool is_control(char c) noexcept {
    return static_cast<unsigned char>(c) < 0x20U || c == '\x7f';
}

/// Whether `text` holds a control character: C0, DEL or, as UTF-8, C1 (U+0080 to
/// U+009F, where U+009B starts an escape sequence like ESC [).
inline bool has_control(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (is_control(text[i]) ||
            (text[i] == '\xc2' && i + 1 < text.size() && (text[i + 1] & 0xe0) == 0x80)) {
            return true;
        }
    }
    return false;
}

/// Source text as an answer shows it. A tab, a newline and the CR before one are layout; of
/// any other control character its Unicode picture is shown (U+240D for a CR, U+241B for an
/// ESC), and U+FFFD for C1, which has none: a reader sees that something is there.
inline std::string visible(std::string_view text) {
    if (!has_control(text)) {
        return std::string(text);
    }
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\xc2' && i + 1 < text.size() && (text[i + 1] & 0xe0) == 0x80) {
            out += "\xef\xbf\xbd";
            ++i;
        } else if (!is_control(c) || c == '\t' || c == '\n') {
            out += c;
        } else if (c == '\r' && text.substr(i + 1, 1) == "\n") {
            continue;
        } else {
            out += "\xe2\x90";
            out += c == '\x7f' ? '\xa1' : static_cast<char>(0x80 + c);
        }
    }
    return out;
}

/// `text` with every control character as a space.
inline std::string one_line(std::string text) {
    if (!has_control(text)) {
        return text;
    }
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool c1 = text[i] == '\xc2' && i + 1 < text.size() && (text[i + 1] & 0xe0) == 0x80;
        out += c1 || is_control(text[i]) ? ' ' : text[i];
        i += c1 ? 1U : 0U;
    }
    return out;
}

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_ONE_LINE_HPP
