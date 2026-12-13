// libFuzzer: arbitrary bytes -> the line table and the wire <-> internal
// position conversion (engine/text), where a wrong answer is an editor's cursor
// in the middle of an emoji. The first byte picks the encoding; the rest is the
// text, valid UTF-8 or not. A finding is a crash, a sanitizer report, an
// exception other than the documented refusals, or a position that does not
// come back as it went.
#include "engine/core/error.hpp"
#include "engine/text/line_index.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace {

using ulsp::core::ByteOffset;
using ulsp::core::LineNo;
using ulsp::text::LineIndex;
using ulsp::text::PositionEncoding;
using ulsp::text::WirePosition;

constexpr std::array encodings{PositionEncoding::utf8, PositionEncoding::utf16,
                               PositionEncoding::utf32};

/// Every offset and every column is tried, each in time linear in its line.
constexpr std::size_t max_text = 2048;

void require(bool holds) {
    if (!holds) {
        std::abort();
    }
}

/// nullopt: the offset is inside a character, which the boundary refuses.
std::optional<WirePosition> wire_of(const LineIndex& index, std::uint32_t offset,
                                    PositionEncoding encoding) {
    try {
        return index.to_wire(ByteOffset{offset}, encoding);
    } catch (const ulsp::core::InvariantError&) {
        return std::nullopt;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0 || size > max_text) {
        return 0;
    }
    const std::string_view bytes(reinterpret_cast<const char*>(data), size);
    const auto encoding = encodings[static_cast<unsigned char>(bytes.front()) % encodings.size()];
    const std::string_view text = bytes.substr(1);
    const LineIndex index(text);

    // Internal -> wire -> internal, from every offset.
    for (std::uint32_t offset = 0; offset <= text.size(); ++offset) {
        const auto wire = wire_of(index, offset, encoding);
        if (!wire) {
            continue;
        }
        const auto back = index.from_wire(*wire, encoding);
        require(back.has_value());
        // Between the \r and the \n of one ending: clamped to the content's end.
        const bool inside_crlf =
            offset > 0 && offset < text.size() && text[offset - 1] == '\r' && text[offset] == '\n';
        require(back.value() == ByteOffset{inside_crlf ? offset - 1 : offset});
    }
    // Wire -> internal -> wire, from every column and one past each line's end.
    for (std::uint32_t line = 0; line < index.line_count(); ++line) {
        const std::string_view content = index.line_text(LineNo{line});
        require(content.find_first_of("\r\n") == std::string_view::npos);
        const std::uint32_t width = ulsp::text::unit_count(content, encoding);
        for (std::uint32_t column = 0; column <= width; ++column) {
            if (const auto offset = index.from_wire({line, column}, encoding)) {
                require(index.to_wire(offset.value(), encoding) == WirePosition{line, column});
            }
        }
        const auto past = index.from_wire({line, width + 1}, encoding);
        require(past.has_value() &&
                index.to_wire(past.value(), encoding) == WirePosition{line, width});
    }
    const auto beyond = index.from_wire({index.line_count(), 0}, encoding);
    require(beyond.has_value() &&
            beyond.value() == ByteOffset{static_cast<std::uint32_t>(text.size())});
    return 0;
}
