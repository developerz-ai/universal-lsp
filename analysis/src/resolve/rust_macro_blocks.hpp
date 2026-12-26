// Where, in a Rust file, a use stands in a block that calls a macro which may write
// items into it: the innermost such block of the use's own module (a `mod` written in
// a block is a scope of its own), by one binary search over boundaries worked out
// once per file.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_MACRO_BLOCKS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_MACRO_BLOCKS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

class RustOpaqueBlocks {
public:
    /// `blocks`: macro blocks, sorted by where they begin, `opaque` whether each may
    /// write items; `modules`: the spans of the file's modules.
    RustOpaqueBlocks(std::span<const extract::Span> blocks, const std::vector<bool>& opaque,
                     std::span<const extract::Span> modules);

    /// Where the innermost opaque block of the module around `at` begins.
    std::optional<std::uint32_t> around(std::uint32_t at) const;

private:
    /// From each offset on, until the next: that block's begin, or kNone.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> marks_;
};

/// Those of one file, and what was asked to tell them: who uses them depends on that too.
struct RustOpaque {
    RustOpaqueBlocks blocks;
    std::vector<Sid> consulted;
    std::vector<std::string> stems;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_MACRO_BLOCKS_HPP
