#include "lsp/wire.hpp"

#include "engine/core/error.hpp"

#include <algorithm>

namespace ulsp::lsp::detail {
namespace {

bool continuation(char c) noexcept {
    return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U;
}

} // namespace

text::WirePosition Locator::position(std::uint32_t byte, text::PositionEncoding encoding) const {
    std::size_t at = std::min<std::size_t>(byte, text_.size());
    while (at > 0 && at < text_.size() && continuation(text_[at])) {
        --at;
    }
    return lines_.to_wire(core::ByteOffset{static_cast<std::uint32_t>(at)}, encoding);
}

std::uint32_t Locator::offset(text::WirePosition position, text::PositionEncoding encoding) const {
    core::Result<core::ByteOffset> offset = lines_.from_wire(position, encoding);
    if (!offset) {
        const core::Error& error = offset.error();
        throw core::ProtocolError(error.seam(), error.problem(), error.fix());
    }
    return offset.value().value();
}

std::uint32_t Locator::line_start_of(std::uint32_t byte) const {
    const auto at = static_cast<std::uint32_t>(std::min<std::size_t>(byte, text_.size()));
    return lines_.line_start(lines_.line_of(core::ByteOffset{at})).value();
}

text::WirePosition parse_position(const rpc::JsonValue& position) {
    return {position.require("line").as_uint32(), position.require("character").as_uint32()};
}

rpc::MutVal position_json(rpc::MutDoc& out, text::WirePosition position) {
    rpc::MutVal p = out.object();
    out.set(p, "line", out.integer(position.line));
    out.set(p, "character", out.integer(position.character));
    return p;
}

rpc::MutVal range_json(rpc::MutDoc& out, const Locator& locator, std::uint32_t begin,
                       std::uint32_t end, text::PositionEncoding encoding) {
    rpc::MutVal range = out.object();
    out.set(range, "start", position_json(out, locator.position(begin, encoding)));
    out.set(range, "end", position_json(out, locator.position(std::max(begin, end), encoding)));
    return range;
}

rpc::MutVal location_json(rpc::MutDoc& out, std::string_view uri, const Locator& locator,
                          std::uint32_t begin, std::uint32_t end, text::PositionEncoding encoding) {
    rpc::MutVal location = out.object();
    out.set(location, "uri", out.string(uri));
    out.set(location, "range", range_json(out, locator, begin, end, encoding));
    return location;
}

} // namespace ulsp::lsp::detail
