#include "engine/text/line_index.hpp"

#include <algorithm>
#include <limits>
#include <string>

namespace ulsp::text {

LineIndex::LineIndex(std::string_view text) : text_(text) {
    if (text.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw core::InvariantError(
            "text::LineIndex", "text of " + std::to_string(text.size()) + " bytes exceeds 4 GiB",
            "reject oversized files where they are loaded (core::MappedFile::open)");
    }
    starts_.push_back(0);
    const auto size = static_cast<std::uint32_t>(text.size());
    for (std::uint32_t i = 0; i < size; ++i) {
        const char c = text[i];
        if (c == '\n') {
            starts_.push_back(i + 1);
        } else if (c == '\r') {
            if (i + 1 < size && text[i + 1] == '\n') {
                ++i;
            }
            starts_.push_back(i + 1);
        }
    }
}

std::uint32_t LineIndex::line_count() const noexcept {
    return static_cast<std::uint32_t>(starts_.size());
}

void LineIndex::check_line(core::LineNo line) const {
    if (line.value() >= line_count()) {
        throw core::InvariantError("text::LineIndex",
                                   "line " + std::to_string(line.value()) + " of " +
                                       std::to_string(line_count()) + " does not exist",
                                   "clamp wire lines in from_wire; internal lines come from here");
    }
}

core::ByteOffset LineIndex::line_start(core::LineNo line) const {
    check_line(line);
    return core::ByteOffset{starts_[line.value()]};
}

std::string_view LineIndex::line_text(core::LineNo line) const {
    check_line(line);
    const std::uint32_t start = starts_[line.value()];
    std::uint32_t end = static_cast<std::uint32_t>(text_.size());
    if (line.value() + 1 < line_count()) {
        end = starts_[line.value() + 1] - 1; // the '\n' or lone '\r'
        if (text_[end] == '\n' && end > start && text_[end - 1] == '\r') {
            --end;
        }
    }
    return text_.substr(start, end - start);
}

core::LineNo LineIndex::line_of(core::ByteOffset offset) const {
    const auto after = std::ranges::upper_bound(starts_, offset.value());
    return core::LineNo{static_cast<std::uint32_t>(after - starts_.begin() - 1)};
}

WirePosition LineIndex::to_wire(core::ByteOffset offset, PositionEncoding encoding) const {
    if (offset.value() > text_.size()) {
        throw core::InvariantError("text::LineIndex::to_wire",
                                   "offset " + std::to_string(offset.value()) +
                                       " is past the end of a " + std::to_string(text_.size()) +
                                       "-byte text",
                                   "the offset was computed against a different text version");
    }
    const core::LineNo line = line_of(offset);
    const std::string_view content = line_text(line);
    const std::uint32_t in_line = std::min(offset.value() - starts_[line.value()],
                                           static_cast<std::uint32_t>(content.size()));
    return {line.value(), byte_to_column(content, in_line, encoding)};
}

core::Result<core::ByteOffset> LineIndex::from_wire(WirePosition position,
                                                    PositionEncoding encoding) const {
    if (position.line >= line_count()) {
        return core::ByteOffset{static_cast<std::uint32_t>(text_.size())};
    }
    const core::LineNo line{position.line};
    auto in_line = column_to_byte(line_text(line), position.character, encoding);
    if (!in_line) {
        return core::fail(in_line.error());
    }
    return core::ByteOffset{starts_[position.line] + in_line.value()};
}

} // namespace ulsp::text
