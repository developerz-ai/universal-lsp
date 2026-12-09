#ifndef ULSP_ENGINE_CORE_PACKED_SCALAR_COLUMN_HPP
#define ULSP_ENGINE_CORE_PACKED_SCALAR_COLUMN_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::core {

/// Independently packed blocks of unsigned bit patterns. A validated view
/// borrows the checkpoint bytes and reads one entry without inflating a block.
class PackedScalarColumn {
public:
    PackedScalarColumn() = default;

    static std::string encode(std::span<const std::uint64_t> values, std::uint8_t scalar_bytes);
    static PackedScalarColumn adopt(std::string_view bytes, std::uint8_t scalar_bytes);

    std::size_t size() const noexcept { return size_; }

    std::uint8_t scalar_bytes() const noexcept { return scalar_bytes_; }

    std::string_view bytes() const noexcept { return bytes_; }

    std::uint64_t operator[](std::size_t index) const noexcept;
    void copy_to(std::span<std::byte> destination) const;

private:
    PackedScalarColumn(std::string_view bytes, std::size_t size, std::uint8_t scalar_bytes)
        : bytes_(bytes), size_(size), scalar_bytes_(scalar_bytes) {}

    std::string_view bytes_;
    std::size_t size_ = 0;
    std::uint8_t scalar_bytes_ = 0;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_PACKED_SCALAR_COLUMN_HPP
