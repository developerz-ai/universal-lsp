// The type of a definition, to be compared with what it was before an edit: where its name is
// written (extract::kWrittenIn) is told by row, and a definition put above moves every row.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WRITTEN_TYPES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WRITTEN_TYPES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string>

namespace ulsp::analysis::resolve {

/// Defs::type of `def`, with the places in it by the names of the definitions.
std::string written_type(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WRITTEN_TYPES_HPP
