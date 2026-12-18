#include "report/redactor.hpp"

#include "engine/core/utf8.hpp"

#include <cstddef>
#include <optional>
#include <string_view>

namespace ulsp::report {
namespace {

bool word_char(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || static_cast<unsigned char>(c) >= 0x80;
}

struct Char {
    char32_t value; // an invalid byte: above U+10FFFF, so it equals only itself
    std::size_t bytes;
};

Char char_at(std::string_view text, std::size_t at) noexcept {
    const auto seq = core::utf8::decode(text, at);
    const auto byte = [&](std::size_t k) { return static_cast<unsigned char>(text[at + k]); };
    if (!seq.valid) {
        return {char32_t{0x110000} + byte(0), seq.bytes};
    }
    if (seq.bytes == 1) {
        return {byte(0), 1};
    }
    char32_t value = byte(0) & (0xFFU >> (seq.bytes + 1));
    for (std::size_t k = 1; k < seq.bytes; ++k) {
        value = (value << 6U) | (byte(k) & 0x3FU);
    }
    return {value, seq.bytes};
}

bool separator(char32_t c) noexcept {
    return c == U'/' || c == U'\\';
}

/// Where `what` ends if it starts at `at`, compared as Windows compares names.
std::optional<std::size_t> folded_match(std::string_view text, std::size_t at,
                                        std::string_view what) noexcept {
    std::size_t i = at;
    for (std::size_t j = 0; j < what.size();) {
        if (i >= text.size()) {
            return std::nullopt;
        }
        const Char a = char_at(text, i);
        const Char b = char_at(what, j);
        const bool same = (separator(a.value) && separator(b.value)) ||
                          simple_fold(a.value) == simple_fold(b.value);
        if (!same) {
            return std::nullopt;
        }
        i += a.bytes;
        j += b.bytes;
    }
    return i;
}

} // namespace

char32_t simple_fold(char32_t c) noexcept {
    if (c >= U'A' && c <= U'Z') {
        return c + 0x20;
    }
    if (c == U'\u00B5') {
        return U'\u03BC'; // micro sign: Greek mu
    }
    if (c >= U'\u00C0' && c <= U'\u00DE' && c != U'\u00D7') {
        return c + 0x20;
    }
    const bool even = c % 2 == 0;
    if ((c >= U'\u0100' && c <= U'\u012F') || (c >= U'\u0132' && c <= U'\u0137') ||
        (c >= U'\u014A' && c <= U'\u0177')) {
        return even ? c + 1 : c;
    }
    if ((c >= U'\u0139' && c <= U'\u0148') || (c >= U'\u0179' && c <= U'\u017E')) {
        return even ? c : c + 1;
    }
    if (c == U'\u0178') {
        return U'\u00FF';
    }
    if (c == U'\u017F') {
        return U's'; // long s
    }
    return c; // U+0130 and U+0131 have no simple folding
}

std::string Redactor::operator()(std::string text) const {
    // A Windows path: a drive letter or a backslash in the home directory.
    const bool windows =
        home_.find('\\') != std::string::npos || (home_.size() > 1 && home_[1] == ':');

    /// The next match of `what` at or after `from`: where it starts and ends.
    struct Match {
        std::size_t at = std::string::npos;
        std::size_t end = std::string::npos;
    };

    const auto find = [&](std::string_view what, std::size_t from) {
        for (std::size_t at = from; at < text.size(); at += char_at(text, at).bytes) {
            if (!windows) {
                if (std::string_view(text).substr(at).starts_with(what)) {
                    return Match{at, at + what.size()};
                }
            } else if (const auto end = folded_match(text, at, what)) {
                return Match{at, *end};
            }
        }
        return Match{};
    };
    const auto replace = [&](std::string_view what, std::string_view with, bool word) {
        Match m = what.empty() ? Match{} : find(what, 0);
        while (m.at != std::string::npos) {
            const bool inside = word && ((m.at > 0 && word_char(text[m.at - 1])) ||
                                         (m.end < text.size() && word_char(text[m.end])));
            std::size_t next = m.end;
            if (!inside) {
                text.replace(m.at, m.end - m.at, with);
                next = m.at + with.size();
            }
            m = find(what, next);
        }
    };
    // The longer first: one spelling may contain the other.
    const bool resolved_first = resolved_.size() > home_.size();
    for (const std::string* home :
         {resolved_first ? &resolved_ : &home_, resolved_first ? &home_ : &resolved_}) {
        if (home->size() > 1) { // "/" is a container's, and everybody's
            replace(*home, "~", false);
        }
    }
    replace(user_, "<user>", true);
    return text;
}

} // namespace ulsp::report
