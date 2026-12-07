#include "engine/text/position.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace ulsp::text {
namespace {

/// One decoded character: its bytes in the source, and its length in each
/// wire encoding. A replacement character (invalid subpart) is U+FFFD.
struct Step {
    std::uint32_t bytes;
    std::uint32_t utf8_units;
    std::uint32_t utf16_units;
};

constexpr Step replacement(std::uint32_t consumed) noexcept {
    return {consumed, 3, 1};
}

constexpr std::uint8_t byte_at(std::string_view text, std::size_t i) noexcept {
    return static_cast<std::uint8_t>(text[i]);
}

/// Strict UTF-8 (Unicode Table 3-7) with maximal-subpart replacement.
Step decode(std::string_view text, std::size_t i) noexcept {
    const std::uint8_t lead = byte_at(text, i);
    if (lead < 0x80) {
        return {1, 1, 1};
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
        return replacement(1);
    }
    std::uint32_t consumed = 1;
    for (std::uint32_t k = 0; k < trailing; ++k) {
        if (i + consumed >= text.size()) {
            return replacement(consumed);
        }
        const std::uint8_t next = byte_at(text, i + consumed);
        if (next < lo || next > hi) {
            return replacement(consumed);
        }
        lo = 0x80;
        hi = 0xBF;
        ++consumed;
    }
    return {consumed, consumed, consumed == 4 ? 2U : 1U};
}

constexpr std::uint32_t units(Step step, PositionEncoding encoding) noexcept {
    switch (encoding) {
    case PositionEncoding::utf8:
        return step.utf8_units;
    case PositionEncoding::utf16:
        return step.utf16_units;
    case PositionEncoding::utf32:
        return 1;
    }
    return 1;
}

constexpr std::uint32_t narrow(std::size_t value) noexcept {
    return static_cast<std::uint32_t>(value);
}

} // namespace

std::string_view wire_name(PositionEncoding encoding) noexcept {
    switch (encoding) {
    case PositionEncoding::utf8:
        return "utf-8";
    case PositionEncoding::utf16:
        return "utf-16";
    case PositionEncoding::utf32:
        return "utf-32";
    }
    return "utf-16";
}

std::optional<PositionEncoding> parse_position_encoding(std::string_view name) noexcept {
    for (const auto encoding :
         {PositionEncoding::utf8, PositionEncoding::utf16, PositionEncoding::utf32}) {
        if (wire_name(encoding) == name) {
            return encoding;
        }
    }
    return std::nullopt;
}

PositionEncoding negotiate_position_encoding(std::span<const std::string_view> offered) noexcept {
    const auto offers = [&](PositionEncoding encoding) {
        return std::ranges::find(offered, wire_name(encoding)) != offered.end();
    };
    if (offers(PositionEncoding::utf8)) {
        return PositionEncoding::utf8;
    }
    if (offers(PositionEncoding::utf32)) {
        return PositionEncoding::utf32;
    }
    return PositionEncoding::utf16;
}

std::size_t ascii_prefix_length(std::string_view text) noexcept {
    constexpr std::uint64_t high_bits = 0x8080808080808080ULL;
    std::size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= text.size(); i += sizeof(std::uint64_t)) {
        std::uint64_t word = 0;
        std::memcpy(&word, text.data() + i, sizeof word);
        if ((word & high_bits) != 0) {
            break;
        }
    }
    while (i < text.size() && byte_at(text, i) < 0x80) {
        ++i;
    }
    return i;
}

std::uint32_t unit_count(std::string_view utf8, PositionEncoding encoding) noexcept {
    std::uint32_t count = 0;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const std::size_t run = ascii_prefix_length(utf8.substr(i));
        count += narrow(run);
        i += run;
        if (i < utf8.size()) {
            const Step step = decode(utf8, i);
            count += units(step, encoding);
            i += step.bytes;
        }
    }
    return count;
}

std::uint32_t byte_to_column(std::string_view line, std::uint32_t byte, PositionEncoding encoding) {
    if (byte > line.size()) {
        throw core::InvariantError(
            "text::byte_to_column",
            "byte " + std::to_string(byte) + " is past the line length " +
                std::to_string(line.size()),
            "internal offsets come from the line index; clamp at the seam that produced it");
    }
    std::uint32_t column = 0;
    std::size_t i = 0;
    while (i < byte) {
        const std::size_t run = std::min(ascii_prefix_length(line.substr(i)), byte - i);
        if (run > 0) {
            column += narrow(run);
            i += run;
            continue;
        }
        const Step step = decode(line, i);
        if (i + step.bytes > byte) {
            throw core::InvariantError(
                "text::byte_to_column",
                "byte " + std::to_string(byte) + " lands inside the character starting at byte " +
                    std::to_string(i),
                "an internal offset must be a character boundary; fix the producer");
        }
        column += units(step, encoding);
        i += step.bytes;
    }
    return column;
}

core::Result<std::uint32_t> column_to_byte(std::string_view line, std::uint32_t column,
                                           PositionEncoding encoding) {
    std::uint32_t at = 0;
    std::size_t i = 0;
    while (i < line.size() && at < column) {
        const std::size_t run =
            std::min<std::size_t>(ascii_prefix_length(line.substr(i)), column - at);
        if (run > 0) {
            at += narrow(run);
            i += run;
            continue;
        }
        const Step step = decode(line, i);
        const std::uint32_t width = units(step, encoding);
        if (at + width > column) {
            return core::fail(core::ProtocolError(
                "text::column_to_byte",
                std::string(wire_name(encoding)) + " column " + std::to_string(column) +
                    " lands inside a character that starts at column " + std::to_string(at),
                "the client must send positions on character boundaries in the negotiated "
                "positionEncoding"));
        }
        at += width;
        i += step.bytes;
    }
    return narrow(i);
}

} // namespace ulsp::text
