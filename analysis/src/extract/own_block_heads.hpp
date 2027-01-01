// What the syntax says of the head of a block that adds to a type
// (analysis/extract/own_blocks.hpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_OWN_BLOCK_HEADS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_OWN_BLOCK_HEADS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/parent_cache.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// kBlockHead of the type `name` where it is the one that the block around adds to, and 0 of
/// any other: of `u8` in `impl From<u8> for Till`, and of `Till` in `impl From<Till> for u8`.
std::uint8_t own_block_mark(std::string_view language, TSNode name, std::string_view source);

/// The types of a file whose definitions are all there, by name: a module has as many blocks as
/// types.
class ExtendedTypes {
public:
    ExtendedTypes(const FileFacts& facts, std::string_view source) : f_(facts), source_(source) {}

    /// The type in this file that a block outside it gives its base to: `extension Outer.Inner:
    /// Base`. Rust's `impl Base for Fake` in `around` names a `Fake` of a function around it or of
    /// its module, and none further out.
    std::uint32_t of(TSNode owner, TSNode more, std::uint32_t around);

private:
    std::uint32_t called(std::string_view qualified);

    const FileFacts& f_;
    std::string_view source_;
    std::optional<std::vector<std::uint32_t>> types_; // by name, then as they are written
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_OWN_BLOCK_HEADS_HPP
