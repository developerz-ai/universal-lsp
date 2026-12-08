// Line table for one text: where each line starts, where its content ends, and
// the wire <-> internal position conversion built on text/position.
//
// Line endings are `\n`, `\r\n` and lone `\r` (LSP 3.17), treated identically.
// A position never lands inside a line ending: an internal offset between the
// `\r` and `\n` of a CRLF clamps to the end of the line's content.
//
// Borrows the text: the `LineIndex` must not outlive the buffer it indexes.
// Built eagerly, one pass; an owner that wants it lazy constructs it on first need.
#ifndef ULSP_ENGINE_TEXT_LINE_INDEX_HPP
#define ULSP_ENGINE_TEXT_LINE_INDEX_HPP

#include "engine/core/error.hpp"
#include "engine/core/strong_id.hpp"
#include "engine/text/position.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::text {

class LineIndex {
public:
    /// Throws `InvariantError` for text over 4 GiB — the loading seam
    /// (core/mapped_file) rejects those before they get here.
    explicit LineIndex(std::string_view text);

    /// Always at least 1: empty text is one empty line, and a trailing line
    /// ending opens a final empty line.
    std::uint32_t line_count() const noexcept;

    core::ByteOffset line_start(core::LineNo line) const;

    /// The line's content, without its line ending.
    std::string_view line_text(core::LineNo line) const;

    /// The line containing `offset`; an offset inside a CRLF belongs to the line it ends.
    core::LineNo line_of(core::ByteOffset offset) const;

    /// Internal offset -> wire position. Throws `InvariantError` past the end
    /// of the text or inside a character (an internal offset is neither).
    WirePosition to_wire(core::ByteOffset offset, PositionEncoding encoding) const;

    /// Wire position -> internal offset, the inbound boundary. A line past the
    /// last clamps to end of text; a column past the line clamps to its end
    /// (never into the line ending). A column inside a character is a `ProtocolError`.
    core::Result<core::ByteOffset> from_wire(WirePosition position,
                                             PositionEncoding encoding) const;

private:
    void check_line(core::LineNo line) const;

    std::string_view text_;
    std::vector<std::uint32_t> starts_;
};

} // namespace ulsp::text

#endif // ULSP_ENGINE_TEXT_LINE_INDEX_HPP
