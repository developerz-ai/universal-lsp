// The position boundary of the LSP methods: every offset a request carries
// in is converted here to a UTF-8 byte, every byte going out converted here
// to the negotiated encoding (docs/engine/position-encoding.md). Nothing
// past this file sees a wire column.
#ifndef ULSP_ENGINE_SRC_LSP_WIRE_HPP
#define ULSP_ENGINE_SRC_LSP_WIRE_HPP

#include "engine/rpc/json.hpp"
#include "engine/text/line_index.hpp"
#include "engine/text/position.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::lsp::detail {

/// Byte offsets of one text <-> wire positions. Borrows the text.
class Locator {
public:
    explicit Locator(std::string_view text) : text_(text), lines_(text) {}

    /// Outbound. A byte past the end clamps to the end, one inside a
    /// character backs off to its start: only disk text that changed since
    /// the index read it produces either, and the answer stays well-formed.
    text::WirePosition position(std::uint32_t byte, text::PositionEncoding encoding) const;

    /// Inbound: `ProtocolError` for a column inside a character.
    std::uint32_t offset(text::WirePosition position, text::PositionEncoding encoding) const;

    std::string_view text() const noexcept { return text_; }

    const text::LineIndex& lines() const noexcept { return lines_; }

    /// The byte where `byte`'s line starts.
    std::uint32_t line_start_of(std::uint32_t byte) const;

private:
    std::string_view text_;
    text::LineIndex lines_;
};

/// `{"line":…,"character":…}` of a `Position` in `params`.
text::WirePosition parse_position(const rpc::JsonValue& position);

rpc::MutVal position_json(rpc::MutDoc& out, text::WirePosition position);

/// `Range` of bytes [begin, end) in `locator`'s text.
rpc::MutVal range_json(rpc::MutDoc& out, const Locator& locator, std::uint32_t begin,
                       std::uint32_t end, text::PositionEncoding encoding);

/// `Location`: `uri` plus `range_json`.
rpc::MutVal location_json(rpc::MutDoc& out, std::string_view uri, const Locator& locator,
                          std::uint32_t begin, std::uint32_t end, text::PositionEncoding encoding);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_WIRE_HPP
