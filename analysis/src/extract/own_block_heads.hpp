// What the syntax says of the head of a block that adds to a type
// (analysis/extract/own_blocks.hpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_OWN_BLOCK_HEADS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_OWN_BLOCK_HEADS_HPP

#include "analysis/parse/parent_cache.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// kBlockHead of the type `name` where it is the one that the block around adds to, and 0 of
/// any other: of `u8` in `impl From<u8> for Till`, and of `Till` in `impl From<Till> for u8`.
std::uint8_t own_block_mark(std::string_view language, TSNode name, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_OWN_BLOCK_HEADS_HPP
