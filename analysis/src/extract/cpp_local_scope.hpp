// What a definition in a C or C++ function's body is seen by (cpp_locals.cpp, and the
// resolver's cpp_blocks.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_LOCAL_SCOPE_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_LOCAL_SCOPE_HPP

#include "analysis/extract/file_facts.hpp"

namespace ulsp::analysis::extract {

/// The block `def` is in, or the whole function. Empty for one outside functions.
inline Span cpp_local_scope(const FileFacts& facts, std::uint32_t def) {
    for (auto row = def; row != kNone; row = facts.defs.parent[row]) {
        if (const auto block = facts.block_of(row); !block.empty()) {
            return block;
        }
        if (row != def && callable(facts.defs.kind[row])) {
            return facts.defs.range[row].bytes;
        }
    }
    return {};
}

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_LOCAL_SCOPE_HPP
