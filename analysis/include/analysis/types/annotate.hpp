// Tier 3 into FileFacts: the seam where solved types become the facts
// resolution reads. Each member reference gets its receiver's type when the
// engine proved one (`Refs::receiver_type`), each definition its type
// (`Defs::type`). Only nominal names cross: a structural or unknown type
// leaves the column empty, and resolution falls back to Tier 2. A property a
// call changes in place (`self.lines.append(l)`, rules `mutating`) is written.
#ifndef ULSP_ANALYSIS_TYPES_ANNOTATE_HPP
#define ULSP_ANALYSIS_TYPES_ANNOTATE_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/types/infer.hpp"

#include <tree_sitter/api.h>

namespace ulsp::analysis::types {

/// `root` and `source` are the tree and text `types` and `facts` were made from.
void annotate(const FileTypes& types, extract::FileFacts& facts, TSNode root,
              std::string_view source);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_ANNOTATE_HPP
