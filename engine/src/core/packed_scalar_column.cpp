#include "engine/core/packed_scalar_column.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <ranges>
#include <utility>

namespace ulsp::core {
namespace {

constexpr std::size_t block_size = 128;
constexpr std::size_t header_size = 16;
constexpr std::size_t sparse_header = 40;
constexpr std::size_t tail_padding = 8;

enum class Mode : std::uint8_t { raw, minimum, ramp, sparse };

[[noreturn]] void invalid(std::string problem) {
    throw InvariantError("core::PackedScalarColumn", std::move(problem),
                         "use a complete and valid packed column");
}

template <class T>
T load(std::string_view bytes, std::size_t at) noexcept {
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

template <class T>
void store(std::string& bytes, std::size_t at, T value) {
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}

constexpr std::size_t align8(std::size_t size) noexcept {
    return (size + 7) & ~std::size_t{7};
}

constexpr std::size_t blocks_for(std::size_t count) noexcept {
    return count / block_size + (count % block_size != 0 ? 1U : 0U);
}

constexpr std::uint64_t mask(unsigned bits) noexcept {
    return bits == 64 ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t{1} << bits) - 1;
}

constexpr std::size_t payload_size(std::size_t count, unsigned width) noexcept {
    return (count * width + 7) / 8;
}

constexpr bool supported_width(std::uint8_t bytes) noexcept {
    return bytes == 1 || bytes == 2 || bytes == 4 || bytes == 8;
}

struct Block {
    Mode mode;
    std::uint8_t width;
    std::uint64_t base;
    std::array<std::uint64_t, 2> bitmap{};
    std::uint64_t common = 0;
};

Block offset_block(Mode mode, std::span<const std::uint64_t> offsets) {
    if (offsets.empty()) {
        return {mode, 0, 0};
    }
    const auto [min, max] = std::ranges::minmax(offsets);
    return {mode, static_cast<std::uint8_t>(std::bit_width(max - min)), min};
}

std::uint64_t most_common(std::span<const std::uint64_t> values) {
    constexpr std::size_t buckets = 2 * block_size;
    std::array<std::uint64_t, buckets> keys;
    std::array<std::uint8_t, buckets> counts{};
    std::uint64_t common = values.front();
    std::uint8_t best = 0;
    for (const auto value : values) {
        // A block can fill at most half the table. Mix the full value so
        // bit patterns with fixed low bytes still spread across buckets.
        const auto mixed = (value ^ (value >> 33)) * 0xff51afd7ed558ccdULL;
        std::size_t slot = static_cast<std::size_t>((mixed ^ (mixed >> 33)) & (buckets - 1));
        while (counts[slot] != 0 && keys[slot] != value) {
            slot = (slot + 1) & (buckets - 1);
        }
        keys[slot] = value;
        const auto count = ++counts[slot];
        if (count > best || (count == best && value < common)) {
            best = count;
            common = value;
        }
    }
    return common;
}

void write_packed(std::string& out, std::size_t start, std::span<const std::uint64_t> values,
                  const Block& block) {
    std::size_t bit = 0;
    for (const auto value : values) {
        std::uint64_t delta = value - block.base;
        unsigned remaining = block.width;
        while (remaining != 0) {
            const auto shift = static_cast<unsigned>(bit % 8);
            const auto part = std::min(remaining, 8U - shift);
            auto& byte = out[start + bit / 8];
            byte = static_cast<char>(static_cast<unsigned char>(byte) |
                                     ((delta & mask(part)) << shift));
            delta >>= part;
            bit += part;
            remaining -= part;
        }
    }
}

std::uint64_t read_packed(std::string_view bytes, std::size_t start, std::size_t index,
                          unsigned width) noexcept {
    if (width == 0) {
        return 0;
    }
    const std::size_t bit = index * width;
    const auto shift = static_cast<unsigned>(bit % 8);
    const auto at = start + bit / 8;
    std::uint64_t word = load<std::uint64_t>(bytes, at) >> shift;
    if (width > 64U - shift) {
        word |= static_cast<std::uint64_t>(load<std::uint8_t>(bytes, at + 8)) << (64U - shift);
    }
    return word & mask(width);
}

std::size_t block_offset(std::string_view bytes, std::size_t block) noexcept {
    return load<std::uint32_t>(bytes, header_size + block * sizeof(std::uint32_t));
}

std::uint64_t read_value(std::string_view bytes, std::size_t at, std::size_t local, Mode mode,
                         unsigned width, std::uint64_t base, unsigned scalar_bytes) noexcept {
    if (mode == Mode::sparse) {
        const auto bits = load<std::uint64_t>(bytes, at + 24 + 8 * (local / 64));
        const auto bit = static_cast<unsigned>(local % 64);
        if ((bits & (std::uint64_t{1} << bit)) == 0) {
            return load<std::uint64_t>(bytes, at + 16);
        }
        const auto preceding =
            local < 64
                ? 0U
                : static_cast<std::size_t>(std::popcount(load<std::uint64_t>(bytes, at + 24)));
        const auto rank = preceding + static_cast<std::size_t>(std::popcount(bits & mask(bit)));
        return base + read_packed(bytes, at + sparse_header, rank, width);
    }
    const auto value = base + read_packed(bytes, at + header_size, local, width);
    return mode == Mode::ramp ? (value + local) & mask(scalar_bytes * 8) : value;
}

void append_block(std::string& out, std::span<const std::uint64_t> values, unsigned scalar_bytes) {
    std::array<std::uint64_t, block_size> ramp_values{};
    std::array<std::uint64_t, block_size> uncommon{};
    std::array<std::uint64_t, 2> bitmap{};
    const auto common = most_common(values);
    const auto scalar_mask = mask(scalar_bytes * 8);
    std::size_t count = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        ramp_values[i] = (values[i] - i) & scalar_mask;
        if (values[i] != common) {
            bitmap[i / 64] |= std::uint64_t{1} << (i % 64);
            uncommon[count++] = values[i];
        }
    }
    const auto ramp = std::span(ramp_values).first(values.size());
    const auto sparse = std::span(uncommon).first(count);
    Block selected = offset_block(Mode::minimum, values);
    auto packed = values;
    auto length = header_size + payload_size(values.size(), selected.width);
    const auto ramp_block = offset_block(Mode::ramp, ramp);
    const auto ramp_length = header_size + payload_size(values.size(), ramp_block.width);
    if (ramp_length < length) {
        selected = ramp_block;
        packed = ramp;
        length = ramp_length;
    }
    auto sparse_block = offset_block(Mode::sparse, sparse);
    const auto sparse_length = sparse_header + payload_size(count, sparse_block.width);
    if (sparse_length < length) {
        sparse_block.bitmap = bitmap;
        sparse_block.common = common;
        selected = sparse_block;
        packed = sparse;
        length = sparse_length;
    }
    const auto raw_length = header_size + values.size() * scalar_bytes;
    if (raw_length <= length) {
        selected = {Mode::raw, 0, 0};
        length = raw_length;
    }

    const auto at = out.size();
    out.resize(at + align8(length));
    store(out, at, selected.mode);
    store(out, at + 1, selected.width);
    store(out, at + 2, static_cast<std::uint16_t>(values.size()));
    store(out, at + 8, selected.base);
    switch (selected.mode) {
    case Mode::raw:
        for (std::size_t i = 0; i < values.size(); ++i) {
            std::memcpy(out.data() + at + header_size + i * scalar_bytes, &values[i], scalar_bytes);
        }
        break;
    case Mode::sparse:
        store(out, at + 16, selected.common);
        store(out, at + 24, selected.bitmap[0]);
        store(out, at + 32, selected.bitmap[1]);
        write_packed(out, at + sparse_header, packed, selected);
        break;
    case Mode::minimum:
    case Mode::ramp:
        write_packed(out, at + header_size, packed, selected);
        break;
    }
}

std::size_t valid_block_length(std::string_view bytes, std::size_t start, std::size_t count,
                               std::uint8_t scalar_bytes) {
    const auto end = bytes.size() - tail_padding;
    if (start > end || end - start < header_size) {
        invalid("truncated block header");
    }
    const auto mode = load<Mode>(bytes, start);
    const auto width = load<std::uint8_t>(bytes, start + 1);
    const auto scalar_bits = static_cast<unsigned>(scalar_bytes) * 8;
    if (load<std::uint16_t>(bytes, start + 2) != count || width > scalar_bits ||
        load<std::uint32_t>(bytes, start + 4) != 0 ||
        load<std::uint64_t>(bytes, start + 8) > mask(scalar_bits)) {
        invalid("invalid block metadata");
    }
    switch (mode) {
    case Mode::raw:
        if (width != 0 || load<std::uint64_t>(bytes, start + 8) != 0) {
            invalid("invalid raw block metadata");
        }
        return align8(header_size + count * scalar_bytes);
    case Mode::minimum:
    case Mode::ramp:
        return align8(header_size + payload_size(count, width));
    case Mode::sparse: {
        if (end - start < sparse_header ||
            load<std::uint64_t>(bytes, start + 16) > mask(scalar_bits)) {
            invalid("truncated or invalid sparse block header");
        }
        const auto low = load<std::uint64_t>(bytes, start + 24);
        const auto high = load<std::uint64_t>(bytes, start + 32);
        if ((low & ~mask(static_cast<unsigned>(std::min<std::size_t>(count, 64)))) != 0 ||
            (high & ~mask(static_cast<unsigned>(count > 64 ? count - 64 : 0))) != 0) {
            invalid("sparse block bitmap extends past its values");
        }
        const auto occupied = static_cast<std::size_t>(std::popcount(low)) +
                              static_cast<std::size_t>(std::popcount(high));
        return align8(sparse_header + payload_size(occupied, width));
    }
    }
    invalid("unknown block encoding");
}

} // namespace

static_assert(std::endian::native == std::endian::little);

std::string PackedScalarColumn::encode(std::span<const std::uint64_t> values,
                                       std::uint8_t scalar_bytes) {
    if (!supported_width(scalar_bytes) ||
        values.size() > std::numeric_limits<std::uint32_t>::max()) {
        invalid("unsupported scalar width or column size");
    }
    const auto scalar_mask = mask(static_cast<unsigned>(scalar_bytes) * 8);
    if (std::ranges::any_of(values, [&](std::uint64_t v) { return v > scalar_mask; })) {
        invalid("value exceeds the column's scalar width");
    }
    const auto count = blocks_for(values.size());
    std::string out(align8(header_size + count * sizeof(std::uint32_t)), '\0');
    store(out, 0, static_cast<std::uint32_t>(values.size()));
    store(out, 4, static_cast<std::uint32_t>(scalar_bytes));
    store(out, 8, static_cast<std::uint32_t>(count));
    for (std::size_t block = 0; block < count; ++block) {
        if (out.size() > std::numeric_limits<std::uint32_t>::max()) {
            invalid("encoded column exceeds four gigabytes");
        }
        store(out, header_size + block * sizeof(std::uint32_t),
              static_cast<std::uint32_t>(out.size()));
        const auto from = block * block_size;
        append_block(out, values.subspan(from, std::min(block_size, values.size() - from)),
                     scalar_bytes);
    }
    out.append(tail_padding, '\0');
    return out;
}

PackedScalarColumn PackedScalarColumn::adopt(std::string_view bytes, std::uint8_t scalar_bytes) {
    if (!supported_width(scalar_bytes) || bytes.size() < header_size + tail_padding) {
        invalid("truncated header or unsupported scalar width");
    }
    const std::size_t size = load<std::uint32_t>(bytes, 0);
    const auto count = blocks_for(size);
    std::size_t cursor = align8(header_size + count * sizeof(std::uint32_t));
    if (load<std::uint32_t>(bytes, 4) != scalar_bytes || load<std::uint32_t>(bytes, 8) != count ||
        load<std::uint32_t>(bytes, 12) != 0 || cursor > bytes.size() - tail_padding ||
        load<std::uint64_t>(bytes, bytes.size() - tail_padding) != 0) {
        invalid("invalid column header or size");
    }
    for (std::size_t block = 0; block < count; ++block) {
        if (load<std::uint32_t>(bytes, header_size + block * sizeof(std::uint32_t)) != cursor) {
            invalid("block offset does not match the preceding block");
        }
        const auto remaining = std::min(block_size, size - block * block_size);
        cursor += valid_block_length(bytes, cursor, remaining, scalar_bytes);
    }
    if (cursor != bytes.size() - tail_padding) {
        invalid("column size does not match its blocks");
    }
    return PackedScalarColumn(bytes, size, scalar_bytes);
}

std::uint64_t PackedScalarColumn::operator[](std::size_t index) const noexcept {
    const auto block = index / block_size;
    const auto local = index % block_size;
    const auto at = block_offset(bytes_, block);
    const auto mode = load<Mode>(bytes_, at);
    if (mode == Mode::raw) {
        std::uint64_t value = 0;
        std::memcpy(&value, bytes_.data() + at + header_size + local * scalar_bytes_,
                    scalar_bytes_);
        return value;
    }
    return read_value(bytes_, at, local, mode, load<std::uint8_t>(bytes_, at + 1),
                      load<std::uint64_t>(bytes_, at + 8), scalar_bytes_);
}

void PackedScalarColumn::copy_to(std::span<std::byte> destination) const {
    if (destination.size() != size_ * scalar_bytes_) {
        invalid("destination does not match the decoded column size");
    }
    for (std::size_t from = 0; from < size_; from += block_size) {
        const auto count = std::min(block_size, size_ - from);
        const auto at = block_offset(bytes_, from / block_size);
        auto* out = destination.data() + from * scalar_bytes_;
        const auto mode = load<Mode>(bytes_, at);
        if (mode == Mode::raw) {
            std::memcpy(out, bytes_.data() + at + header_size, count * scalar_bytes_);
            continue;
        }
        const auto width = load<std::uint8_t>(bytes_, at + 1);
        const auto base = load<std::uint64_t>(bytes_, at + 8);
        for (std::size_t i = 0; i < count; ++i) {
            const auto value = read_value(bytes_, at, i, mode, width, base, scalar_bytes_);
            std::memcpy(out + i * scalar_bytes_, &value, scalar_bytes_);
        }
    }
}

} // namespace ulsp::core
