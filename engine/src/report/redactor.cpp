#include "report/redactor.hpp"

#include "engine/core/utf8.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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

/// One character against another, in any case, as Windows compares file names.
bool same_letter(char32_t a, char32_t b) noexcept {
#if defined(_WIN32)
    const auto utf16 = [](char32_t c, std::array<wchar_t, 2>& out) -> int {
        if (c > 0xFFFF && c <= 0x10FFFF) {
            out = {static_cast<wchar_t>(0xD800 + ((c - 0x10000) >> 10U)),
                   static_cast<wchar_t>(0xDC00 + ((c - 0x10000) & 0x3FFU))};
            return 2;
        }
        out[0] = static_cast<wchar_t>(c > 0xFFFF ? char32_t{0xFFFD} : c);
        return 1;
    };
    std::array<wchar_t, 2> x{};
    std::array<wchar_t, 2> y{};
    const int nx = utf16(a, x);
    const int ny = utf16(b, y);
    return a == b || ::CompareStringOrdinal(x.data(), nx, y.data(), ny, TRUE) == CSTR_EQUAL;
#else
    return simple_fold(a) == simple_fold(b);
#endif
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
        const bool same =
            (separator(a.value) && separator(b.value)) ||
            (a.value <= 0x10FFFF && b.value <= 0x10FFFF && same_letter(a.value, b.value)) ||
            a.value == b.value;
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
    if (c >= U'\u0391' && c <= U'\u03AB' && c != U'\u03A2') {
        return c + 0x20; // Greek capitals
    }
    switch (c) {
    case U'\u0386':
        return U'\u03AC';
    case U'\u0388':
    case U'\u0389':
    case U'\u038A':
        return c + 0x25;
    case U'\u038C':
        return U'\u03CC';
    case U'\u038E':
    case U'\u038F':
        return c + 0x3F;
    case U'\u03C2':
        return U'\u03C3'; // final sigma
    case U'\u04C0':
        return U'\u04CF';
    default:
        break;
    }
    if (c >= U'\u0400' && c <= U'\u040F') {
        return c + 0x50; // Cyrillic capitals with marks
    }
    if (c >= U'\u0410' && c <= U'\u042F') {
        return c + 0x20; // Cyrillic capitals
    }
    if ((c >= U'\u0460' && c <= U'\u0481') || (c >= U'\u048A' && c <= U'\u04BF') ||
        (c >= U'\u04D0' && c <= U'\u052F')) {
        return even ? c + 1 : c;
    }
    if (c >= U'\u04C1' && c <= U'\u04CE') {
        return even ? c : c + 1;
    }
    return c; // U+0130 and U+0131 have no simple folding
}

Redactor::Redactor(std::vector<std::string> homes, std::vector<std::string> users)
    : homes_(std::move(homes)), users_(std::move(users)) {
    const auto longest_first = [](std::vector<std::string>& names) {
        std::ranges::sort(names, [](const std::string& a, const std::string& b) {
            return a.size() != b.size() ? a.size() > b.size() : a < b;
        });
        names.erase(std::unique(names.begin(), names.end()), names.end());
    };
    // "/" is a container's, and everybody's; "" names nothing.
    std::erase_if(homes_, [](const std::string& home) { return home.size() <= 1; });
    std::erase_if(users_, [](const std::string& user) { return user.empty(); });
    longest_first(homes_);
    longest_first(users_);
}

std::string Redactor::operator()(std::string text) const {
    /// The next match of `what` at or after `from`: where it starts and ends.
    struct Match {
        std::size_t at = std::string::npos;
        std::size_t end = std::string::npos;
    };

    const auto find = [&](std::string_view what, bool windows, std::size_t from) {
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
    const auto replace = [&](std::string_view what, bool windows, std::string_view with,
                             bool word) {
        Match m = what.empty() ? Match{} : find(what, windows, 0);
        while (m.at != std::string::npos) {
            const bool inside = word && ((m.at > 0 && word_char(text[m.at - 1])) ||
                                         (m.end < text.size() && word_char(text[m.end])));
            std::size_t next = m.end;
            if (!inside) {
                text.replace(m.at, m.end - m.at, with);
                next = m.at + with.size();
            }
            m = find(what, windows, next);
        }
    };
    // A Windows path: a drive letter or a backslash in it.
    const auto is_windows = [](std::string_view home) {
        return home.find('\\') != std::string_view::npos || (home.size() > 1 && home[1] == ':');
    };
    bool any_windows = false;
    for (const std::string& home : homes_) {
        any_windows = any_windows || is_windows(home);
        replace(home, is_windows(home), "~", false);
    }
    for (const std::string& user : users_) {
        replace(user, any_windows, "<user>", true);
    }
    return text;
}

Redactor redactor_for(const Environment& environment) {
    namespace fs = std::filesystem;
    std::vector<std::string> homes;
    for (const std::string_view variable : {"HOME", "USERPROFILE"}) {
        const auto home = environment(variable);
        if (!home) {
            continue;
        }
        homes.push_back(*home);
        std::error_code ec;
        if (const fs::path resolved = fs::weakly_canonical(*home, ec); !ec) {
            homes.push_back(resolved.string());
        }
    }
    std::vector<std::string> users;
    for (const std::string_view variable : {"USER", "LOGNAME", "USERNAME"}) {
        if (auto user = environment(variable)) {
            users.push_back(std::move(*user));
        }
    }
    if (users.empty() && !homes.empty()) {
        users.push_back(fs::path(homes.front()).filename().string());
    }
    return {std::move(homes), std::move(users)};
}

} // namespace ulsp::report
