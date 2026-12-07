// The engine's one UTF-8 decoder: strict (Unicode Table 3-7), with WHATWG
// maximal-subpart recovery — an invalid sequence is the bytes a client's
// TextDecoder skips before emitting one U+FFFD. Wire-position conversion
// (text/position) and the log's JSON escaping (core/log) share it, so they
// agree on what a character is.
#ifndef ULSP_ENGINE_CORE_UTF8_HPP
#define ULSP_ENGINE_CORE_UTF8_HPP

#include <cstddef>
#include <cstdint>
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

} // namespace ulsp::core::utf8

#endif // ULSP_ENGINE_CORE_UTF8_HPP
