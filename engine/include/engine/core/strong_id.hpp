// Strong typedefs for ids and offsets. A byte offset passed where a UTF-16
// offset is expected is the position-encoding bug class; here it is a compile
// error instead of a panic in someone's editor (docs/engine/position-encoding.md).
#ifndef ULSP_ENGINE_CORE_STRONG_ID_HPP
#define ULSP_ENGINE_CORE_STRONG_ID_HPP

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace ulsp::core {

template <class Tag, std::unsigned_integral Rep>
class StrongId {
public:
    using rep_type = Rep;

    constexpr StrongId() noexcept = default;

    constexpr explicit StrongId(Rep value) noexcept : value_(value) {}

    constexpr Rep value() const noexcept { return value_; }

    friend constexpr bool operator==(StrongId, StrongId) noexcept = default;
    friend constexpr auto operator<=>(StrongId, StrongId) noexcept = default;

private:
    Rep value_{};
};

// Every offset is 32-bit: LSP's `uinteger` is 32-bit on the wire, and a file
// over 4 GiB is rejected at the seam that reads it (text/line_index).
using FileId = StrongId<struct FileIdTag, std::uint32_t>;
using SymbolIdx = StrongId<struct SymbolIdxTag, std::uint32_t>;
using StringId = StrongId<struct StringIdTag, std::uint32_t>;
using ByteOffset = StrongId<struct ByteOffsetTag, std::uint32_t>;
using Utf16Offset = StrongId<struct Utf16OffsetTag, std::uint32_t>;
using LineNo = StrongId<struct LineNoTag, std::uint32_t>;

} // namespace ulsp::core

template <class Tag, class Rep>
struct std::hash<ulsp::core::StrongId<Tag, Rep>> {
    std::size_t operator()(ulsp::core::StrongId<Tag, Rep> id) const noexcept {
        return std::hash<Rep>{}(id.value());
    }
};

#endif // ULSP_ENGINE_CORE_STRONG_ID_HPP
