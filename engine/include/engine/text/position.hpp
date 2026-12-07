// UTF-8 <-> wire-encoding column conversion. The engine indexes text in UTF-8
// bytes; UTF-16 / UTF-32 columns exist only on the wire. These functions are the
// boundary — nothing else in the engine converts (docs/engine/position-encoding.md).
//
// Text is decoded the way a client's TextDecoder decodes it: strict UTF-8, and
// each maximal invalid subpart (WHATWG "replacement" decoding) is one U+FFFD —
// 1 UTF-16 unit, 1 UTF-32 unit, 3 UTF-8 units. So a file that is not valid UTF-8
// still converts totally, and agrees with the column a client computes for it.
#ifndef ULSP_ENGINE_TEXT_POSITION_HPP
#define ULSP_ENGINE_TEXT_POSITION_HPP

#include "engine/core/error.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::text {

/// LSP 3.17 `PositionEncodingKind`.
enum class PositionEncoding : std::uint8_t { utf8, utf16, utf32 };

/// The wire spelling: "utf-8", "utf-16", "utf-32".
std::string_view wire_name(PositionEncoding encoding) noexcept;

/// Parses a wire spelling; nullopt for a kind this server does not know.
std::optional<PositionEncoding> parse_position_encoding(std::string_view name) noexcept;

/// Picks the encoding from the client's `general.positionEncodings` at
/// `initialize`: UTF-8 (identity with internal offsets on well-formed text —
/// each invalid subpart is 3 units, its U+FFFD), then UTF-32, else
/// UTF-16 — the mandatory fallback a client may assume without saying so.
/// Unknown names are ignored, not rejected: a newer client may offer more.
PositionEncoding negotiate_position_encoding(std::span<const std::string_view> offered) noexcept;

/// A `Position` exactly as it crosses the wire: `character` is in the
/// negotiated encoding's code units. Never stored inside the engine.
struct WirePosition {
    std::uint32_t line = 0;
    std::uint32_t character = 0;

    friend bool operator==(WirePosition, WirePosition) noexcept = default;
};

/// Length of the ASCII-only prefix of `text`. Eight bytes per step: the fast
/// path every conversion takes first, because most source text is ASCII.
std::size_t ascii_prefix_length(std::string_view text) noexcept;

/// LSP 3.17 `uinteger`: the largest `Position.character` the wire can carry.
inline constexpr std::uint64_t max_wire_column = 0x7FFF'FFFF;

/// `units` narrowed to a wire column. Throws `ProtocolError` past
/// `max_wire_column`: replacement expands invalid bytes up to 3x, so a line
/// under the 4 GiB load cap can still be wider than any `Position`. Every
/// outbound count narrows here, never by a cast.
std::uint32_t checked_wire_column(std::uint64_t units);

/// Code units of `encoding` in `utf8`; `ProtocolError` past `max_wire_column`.
std::uint32_t unit_count(std::string_view utf8, PositionEncoding encoding);

/// Column, in `encoding` units, of byte `byte` within `line` (no line ending).
/// Throws `InvariantError` when `byte` is past the end or inside a character:
/// an internal offset is a character boundary by construction. `ProtocolError`
/// when the column is past `max_wire_column`.
std::uint32_t byte_to_column(std::string_view line, std::uint32_t byte, PositionEncoding encoding);

/// Byte within `line` (no line ending) where `column` lands. A column past the
/// end clamps to the line length (LSP 3.17, `Position`). A column inside a
/// character — half a surrogate pair — is a `ProtocolError`: the client sent
/// a position no correct client can produce.
core::Result<std::uint32_t> column_to_byte(std::string_view line, std::uint32_t column,
                                           PositionEncoding encoding);

} // namespace ulsp::text

#endif // ULSP_ENGINE_TEXT_POSITION_HPP
