// The engine's one UTF-8 decoder: strict (Unicode Table 3-7), with WHATWG
// maximal-subpart recovery — an invalid sequence is the bytes a client's
// TextDecoder skips before emitting one U+FFFD. Wire-position conversion
// (text/position) and the log's JSON escaping (core/log) share it, so they
// agree on what a character is.
#ifndef ULSP_ENGINE_CORE_UTF8_HPP
#define ULSP_ENGINE_CORE_UTF8_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::core::utf8 {

/// One step of decoding: `bytes` consumed, and whether they were a valid
/// character (`false`: a maximal invalid subpart, decoded as one U+FFFD).
struct Sequence {
    std::uint32_t bytes;
    bool valid;
};

/// Decodes the character starting at `i`; `i < text.size()` is the caller's precondition.
inline Sequence decode(std::string_view text, std::size_t i) noexcept {
    const auto byte_at = [&](std::size_t at) { return static_cast<std::uint8_t>(text[at]); };
    const std::uint8_t lead = byte_at(i);
    if (lead < 0x80) {
        return {1, true};
    }
    std::uint32_t trailing = 0;
    std::uint8_t lo = 0x80;
    std::uint8_t hi = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        trailing = 1;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        trailing = 2;
        lo = lead == 0xE0 ? std::uint8_t{0xA0} : lo; // overlong
        hi = lead == 0xED ? std::uint8_t{0x9F} : hi; // UTF-16 surrogates
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        trailing = 3;
        lo = lead == 0xF0 ? std::uint8_t{0x90} : lo; // overlong
        hi = lead == 0xF4 ? std::uint8_t{0x8F} : hi; // past U+10FFFF
    } else {
        return {1, false};
    }
    std::uint32_t consumed = 1;
    for (std::uint32_t k = 0; k < trailing; ++k) {
        if (i + consumed >= text.size()) {
            return {consumed, false};
        }
        const std::uint8_t next = byte_at(i + consumed);
        if (next < lo || next > hi) {
            return {consumed, false};
        }
        lo = 0x80;
        hi = 0xBF;
        ++consumed;
    }
    return {consumed, true};
}

/// Whether all of `text` is valid.
inline bool valid(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const Sequence seq = decode(text, i);
        if (!seq.valid) {
            return false;
        }
        i += seq.bytes;
    }
    return true;
}

/// The first `max` bytes of `text`, less the start of a character they would cut in half.
inline std::string_view head(std::string_view text, std::size_t max) noexcept {
    if (text.size() <= max) {
        return text;
    }
    constexpr std::size_t longest = 4; // bytes of one character
    for (std::size_t cut = max; cut + longest > max; --cut) {
        if ((static_cast<std::uint8_t>(text[cut]) & 0xC0U) != 0x80U) {
            return text.substr(0, cut);
        }
        if (cut == 0) {
            break;
        }
    }
    return text.substr(0, max); // no character: nothing to keep whole
}

/// `text` with each invalid sequence as one U+FFFD.
inline std::string repaired(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const Sequence seq = decode(text, i);
        out += seq.valid ? text.substr(i, seq.bytes) : std::string_view("\xef\xbf\xbd");
        i += seq.bytes;
    }
    return out;
}

/// The character `cp` at the end of `out`: U+FFFD for a number that is none, half a surrogate pair
/// or one past U+10FFFF.
inline void append(std::string& out, std::uint32_t cp) {
    if ((cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
        cp = 0xFFFD;
    }
    const auto rest = [&](std::uint32_t shift) {
        out += static_cast<char>(0x80U | ((cp >> shift) & 0x3FU));
    };
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0U | (cp >> 6U));
        rest(0);
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0U | (cp >> 12U));
        rest(6);
        rest(0);
    } else {
        out += static_cast<char>(0xF0U | (cp >> 18U));
        rest(12);
        rest(6);
        rest(0);
    }
}

/// Whether `text` is UTF-16: no half of a surrogate pair stands alone in it.
template <class Unit>
bool valid_utf16(std::basic_string_view<Unit> text) {
    bool high = false; // the unit before is the first half of a pair
    for (const Unit unit : text) {
        const auto half = static_cast<std::uint16_t>(unit) & 0xFC00U;
        if (high != (half == 0xDC00U)) {
            return false;
        }
        high = half == 0xD800U;
    }
    return !high;
}

/// UTF-16 that nobody has checked, such as the name of a file on Windows: half a surrogate pair
/// is one U+FFFD. `std::filesystem::path::u8string` throws for one.
template <class Unit>
std::string from_utf16(std::basic_string_view<Unit> text) {
    const auto unit = [&](std::size_t i) -> std::uint32_t {
        return i < text.size() ? static_cast<std::uint16_t>(text[i]) : 0U;
    };
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::uint32_t cp = unit(i);
        if (cp >= 0xD800 && cp <= 0xDBFF && unit(i + 1) >= 0xDC00 && unit(i + 1) <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10U) + (unit(++i) - 0xDC00);
        }
        append(out, cp);
    }
    return out;
}

} // namespace ulsp::core::utf8

#endif // ULSP_ENGINE_CORE_UTF8_HPP
