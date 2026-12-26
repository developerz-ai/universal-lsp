// Reads DefExtents off the trees a file's definitions came from (analysis/extract/def_extents.hpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_DEF_EXTENTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_DEF_EXTENTS_HPP

#include "analysis/extract/def_extents.hpp"
#include "analysis/extract/file_facts.hpp"
#include "doc_comments.hpp"

#include <tree_sitter/api.h>

#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// `nodes`: of each row of `defs`. `wrappers`: `extraction.wrappers` of the file's languages.
struct ExtentSource {
    const Defs& defs;
    std::span<const TSNode> nodes;
    std::string_view source;
    std::vector<std::string_view> wrappers;
    const DocContext& context;
};

/// Fills `out` for `out.row`. Asks parse::parent_of and siblings_before: needs a ParentCache.
void def_extents(const ExtentSource& from, DefExtents& out);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_DEF_EXTENTS_HPP
