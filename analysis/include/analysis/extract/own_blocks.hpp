// A block that adds to a type from outside it: Rust's `impl Till {}` and `impl Shop for Till {}`,
// Swift's `extension Till {}`, Elixir's `defimpl Shop, for: Till`. Its head names the type as any
// use does, and a rename has to write it, but it is no use: a type that has nothing else is not
// used (indexer::OwnBlocks).
#ifndef ULSP_ANALYSIS_EXTRACT_OWN_BLOCKS_HPP
#define ULSP_ANALYSIS_EXTRACT_OWN_BLOCKS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract {

/// Whether files of `language` have any.
constexpr bool has_own_blocks(std::string_view language) noexcept {
    return language == "rust" || language == "swift" || language == "elixir";
}

/// In Refs::mixin of a type: it is the one that such a block adds to.
inline constexpr std::uint8_t kBlockHead = 1U << 4U;

inline bool heads_own_block(const Refs& refs, std::uint32_t row) {
    return refs.context[row] == RefContext::type && (refs.mixin[row] & kBlockHead) != 0;
}

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_OWN_BLOCKS_HPP
