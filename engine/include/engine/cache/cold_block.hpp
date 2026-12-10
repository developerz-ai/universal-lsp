#ifndef ULSP_ENGINE_CACHE_COLD_BLOCK_HPP
#define ULSP_ENGINE_CACHE_COLD_BLOCK_HPP

#include <string>
#include <string_view>

namespace ulsp::cache {

/// A cache block starts with 0 for raw bytes or 1 for one Zstandard frame.
std::string encode_cold_block(std::string_view bytes);

/// Returns a view of the raw block or of decoded bytes in scratch.
std::string_view decode_cold_block(std::string_view block, std::string& scratch);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_COLD_BLOCK_HPP
