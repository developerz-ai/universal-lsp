#include "engine/text/position.hpp"

#include "engine/core/utf8.hpp"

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

Step decode(std::string_view text, std::size_t i) noexcept {
    const core::utf8::Sequence seq = core::utf8::decode(text, i);
    if (!seq.valid) {
        return replacement(seq.bytes);
    }
    return {seq.bytes, seq.bytes, seq.bytes == 4 ? 2U : 1U};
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

std::uint32_t checked_wire_column(std::uint64_t units) {
    if (units > max_wire_column) {
        throw core::ProtocolError(
            "text::checked_wire_column",
            "column of " + std::to_string(units) + " code units exceeds LSP's uinteger maximum " +
                std::to_string(max_wire_column),
            "the line is too wide to address over LSP; exclude the file (it is not source)");
    }
    return static_cast<std::uint32_t>(units);
}

std::uint32_t unit_count(std::string_view utf8, PositionEncoding encoding) {
    std::uint64_t count = 0;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const std::size_t run = ascii_prefix_length(utf8.substr(i));
        count += run;
        i += run;
        if (i < utf8.size()) {
            const Step step = decode(utf8, i);
            count += units(step, encoding);
            i += step.bytes;
        }
    }
    return checked_wire_column(count);
}

std::uint32_t byte_to_column(std::string_view line, std::uint32_t byte, PositionEncoding encoding) {
    if (byte > line.size()) {
        throw core::InvariantError(
            "text::byte_to_column",
            "byte " + std::to_string(byte) + " is past the line length " +
                std::to_string(line.size()),
            "internal offsets come from the line index; clamp at the seam that produced it");
    }
    std::uint64_t column = 0;
    std::size_t i = 0;
    while (i < byte) {
        // Bounded by the distance left: byte 1 of a long ASCII line scans one byte.
        const std::size_t run = ascii_prefix_length(line.substr(i, byte - i));
        if (run > 0) {
            column += run;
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
    return checked_wire_column(column);
}

core::Result<std::uint32_t> column_to_byte(std::string_view line, std::uint32_t column,
                                           PositionEncoding encoding) {
    std::uint32_t at = 0;
    std::size_t i = 0;
    while (i < line.size() && at < column) {
        // ASCII is one unit per byte in every encoding: scan at most `column - at` bytes.
        const std::size_t run = ascii_prefix_length(line.substr(i, column - at));
        if (run > 0) {
            at += narrow(run);
            i += run;
            continue;
        }
        const Step step = decode(line, i);
        const std::uint32_t width = units(step, encoding);
        if (width > column - at) { // `at + width` could wrap near 2^32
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
