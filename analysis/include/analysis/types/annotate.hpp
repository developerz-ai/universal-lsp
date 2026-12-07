// Tier 3 into FileFacts: the seam where solved types become the facts
// resolution reads. Each member reference gets its receiver's type when the
// engine proved one (`Refs::receiver_type`), each definition its type
// (`Defs::type`). Only nominal names cross: a structural or unknown type
// leaves the column empty, and resolution falls back to Tier 2.
#ifndef ULSP_ANALYSIS_TYPES_ANNOTATE_HPP
#define ULSP_ANALYSIS_TYPES_ANNOTATE_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/types/infer.hpp"

namespace ulsp::analysis::types {

void annotate(const FileTypes& types, extract::FileFacts& facts);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_ANNOTATE_HPP
