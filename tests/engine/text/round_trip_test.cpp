// Property tests: internal offset -> wire -> internal is identity for every
// boundary of a generated document, in every encoding; and on arbitrary bytes
// (invalid UTF-8 included) the conversion stays total and self-consistent.
// Fixed seeds: a red run must reproduce.
#include "engine/text/line_index.hpp"

#include <gtest/gtest.h>

#include <array>
#include <random>
#include <string>
#include <vector>

namespace {

using ulsp::core::ByteOffset;
using ulsp::core::LineNo;
using ulsp::text::LineIndex;
using ulsp::text::PositionEncoding;

constexpr std::array encodings{PositionEncoding::utf8, PositionEncoding::utf16,
                               PositionEncoding::utf32};

void append_utf8(std::string& out, char32_t cp) {
    const auto put = [&](std::uint32_t v) { out.push_back(static_cast<char>(v)); };
    const auto c = static_cast<std::uint32_t>(cp);
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xC0 | (c >> 6));
        put(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        put(0xE0 | (c >> 12));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    } else {
        put(0xF0 | (c >> 18));
        put(0x80 | ((c >> 12) & 0x3F));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    }
}

/// A document mixing every width and every line ending; returns the byte
/// offsets that are character boundaries and not inside a CRLF.
struct Document {
    std::string text;
    std::vector<std::uint32_t> boundaries;
};

Document generate(std::mt19937& rng, std::size_t characters) {
    std::uniform_int_distribution<int> kind(0, 9);
    const auto in = [&](std::uint32_t lo, std::uint32_t hi) {
        return static_cast<char32_t>(std::uniform_int_distribution<std::uint32_t>(lo, hi)(rng));
    };
    Document doc;
    for (std::size_t i = 0; i < characters; ++i) {
        doc.boundaries.push_back(static_cast<std::uint32_t>(doc.text.size()));
        switch (kind(rng)) {
        case 0:
            doc.text += "\r\n";
            break;
        case 1:
            doc.text += (i % 2 == 0) ? "\n" : "\rx"; // a lone CR never meets an LF
            break;
        case 2:
            append_utf8(doc.text, in(0x80, 0x7FF));
            break;
        case 3: {
            char32_t cp = in(0x800, 0xFFFF);
            if (cp >= 0xD800 && cp <= 0xDFFF) {
                cp = 0x4E2D; // surrogates are not scalar values
            }
            append_utf8(doc.text, cp);
            break;
        }
        case 4:
            append_utf8(doc.text, in(0x10000, 0x10FFFF));
            break;
        case 5:
            doc.text += "\xE2\x80\x8D"; // ZWJ
            break;
        default:
            append_utf8(doc.text, in(0x20, 0x7E));
            break;
        }
    }
    doc.boundaries.push_back(static_cast<std::uint32_t>(doc.text.size()));
    return doc;
}

TEST(EngineRoundTrip, EveryBoundaryOfValidUtf8RoundTripsInEveryEncoding) {
    std::mt19937 rng(0x5EED);
    for (int round = 0; round < 50; ++round) {
        const Document doc = generate(rng, 200);
        const LineIndex index(doc.text);
        for (const auto encoding : encodings) {
            for (const std::uint32_t offset : doc.boundaries) {
                const auto wire = index.to_wire(ByteOffset{offset}, encoding);
                const auto back = index.from_wire(wire, encoding);
                ASSERT_TRUE(back.has_value()) << back.error().what();
                ASSERT_EQ(back.value(), ByteOffset{offset})
                    << "round " << round << " encoding " << ulsp::text::wire_name(encoding);
            }
        }
    }
}

TEST(EngineRoundTrip, EveryLegalWireColumnRoundTrips) {
    std::mt19937 rng(0xC0FFEE);
    for (int round = 0; round < 20; ++round) {
        const Document doc = generate(rng, 120);
        const LineIndex index(doc.text);
        for (const auto encoding : encodings) {
            for (std::uint32_t line = 0; line < index.line_count(); ++line) {
                const auto content = index.line_text(LineNo{line});
                const std::uint32_t width = ulsp::text::unit_count(content, encoding);
                for (std::uint32_t column = 0; column <= width; ++column) {
                    const auto offset = index.from_wire({line, column}, encoding);
                    if (!offset) {
                        continue; // mid-character: rejected, never mapped
                    }
                    ASSERT_EQ(index.to_wire(offset.value(), encoding),
                              (ulsp::text::WirePosition{line, column}));
                }
            }
        }
    }
}

TEST(EngineRoundTrip, ArbitraryBytesConvertTotallyAndConsistently) {
    std::mt19937 rng(0xBAD5EED);
    std::uniform_int_distribution<int> byte(0, 255);
    for (int round = 0; round < 200; ++round) {
        std::string line(32, '\0');
        for (char& c : line) {
            c = static_cast<char>(byte(rng));
            c = (c == '\n' || c == '\r') ? 'x' : c;
        }
        for (const auto encoding : encodings) {
            const std::uint32_t width = ulsp::text::unit_count(line, encoding);
            for (std::uint32_t column = 0; column <= width; ++column) {
                const auto at = ulsp::text::column_to_byte(line, column, encoding);
                if (at) {
                    ASSERT_EQ(ulsp::text::byte_to_column(line, at.value(), encoding), column);
                }
            }
            for (std::uint32_t b = 0; b <= line.size(); ++b) {
                try {
                    const std::uint32_t column = ulsp::text::byte_to_column(line, b, encoding);
                    ASSERT_EQ(ulsp::text::column_to_byte(line, column, encoding).value(), b);
                } catch (const ulsp::core::InvariantError&) {
                    // b is inside a decoded character: rejected, never mapped.
                }
            }
        }
    }
}

} // namespace
