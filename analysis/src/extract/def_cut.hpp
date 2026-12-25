// What to take out of a file for one definition to be gone and no other harmed
// (DefExtent::cut): its own part of the list or the line it stands in, with the separator
// that goes with it. Where the tree does not say that the rest means what it did, nothing.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_DEF_CUT_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_DEF_CUT_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

struct CutSource {
    const Defs& defs;
    std::span<const TSNode> nodes; // per row
    std::string_view source;
};

struct Cut {
    std::vector<Span> spans; // in document order; empty: not certain, and why
    std::string uncertain;
};

/// `outer`: the outermost node that is there for definition `row` alone. `whole`: its bytes,
/// with what stands before it that belongs to it.
Cut cut_of(const CutSource& from, std::uint32_t row, TSNode outer, Span whole);

/// DefExtent::previous and `next` of the same.
struct Beside {
    std::uint32_t previous = 0;
    std::uint32_t next = 0;
};

Beside beside(const CutSource& from, std::uint32_t row, TSNode outer, Span whole);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_DEF_CUT_HPP
