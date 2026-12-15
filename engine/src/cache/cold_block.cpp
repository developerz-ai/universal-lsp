#include "engine/cache/cold_block.hpp"

#include "engine/cache/byte_codec.hpp"

#include <zstd.h>

#include <cstdint>
#include <limits>

namespace ulsp::cache {
namespace {

constexpr unsigned char raw = 0;
constexpr unsigned char zstd = 1;
constexpr std::size_t min_block = 128;
// 3 is 3-5% smaller than 1 on a cache's blocks for a tenth more time; the levels past it
// buy 2% more for three times as much (docs/engine/performance.md, 2026-12-15).
constexpr int level = 3;
constexpr auto max_size = std::numeric_limits<std::uint32_t>::max();
constexpr std::uint64_t max_expansion = 1024;

bool reasonable(std::uint64_t decoded, std::size_t encoded) {
    return decoded <= max_size && (decoded + max_expansion - 1) / max_expansion <= encoded;
}

} // namespace

std::string encode_cold_block(std::string_view bytes) {
    if (bytes.size() >= min_block && bytes.size() <= max_size) {
        const auto capacity = ZSTD_compressBound(bytes.size());
        std::string block(1 + capacity, static_cast<char>(zstd));
        const auto size =
            ZSTD_compress(block.data() + 1, capacity, bytes.data(), bytes.size(), level);
        if (ZSTD_isError(size)) {
            throw core::InvariantError("cache::encode_cold_block", ZSTD_getErrorName(size),
                                       "rebuild with the pinned Zstandard library");
        }
        if (size < bytes.size() && reasonable(bytes.size(), size)) {
            block.resize(1 + size);
            return block;
        }
    }
    std::string block(1, static_cast<char>(raw));
    block += bytes;
    return block;
}

std::string_view decode_cold_block(std::string_view block, std::string& scratch) {
    if (block.empty()) {
        throw CacheRejected("cache::decode_cold_block", "missing cache block tag");
    }
    const auto tag = static_cast<unsigned char>(block.front());
    block.remove_prefix(1);
    if (tag == raw) {
        return block;
    }
    if (tag != zstd) {
        throw CacheRejected("cache::decode_cold_block", "unknown cache block tag");
    }
    const auto size = ZSTD_getFrameContentSize(block.data(), block.size());
    if (!reasonable(size, block.size()) ||
        ZSTD_findFrameCompressedSize(block.data(), block.size()) != block.size()) {
        throw CacheRejected("cache::decode_cold_block", "invalid compressed cache frame");
    }
    scratch.resize(static_cast<std::size_t>(size));
    const auto written =
        ZSTD_decompress(scratch.data(), scratch.size(), block.data(), block.size());
    if (written != size) {
        throw CacheRejected("cache::decode_cold_block", "compressed cache frame size mismatch");
    }
    return scratch;
}

} // namespace ulsp::cache
