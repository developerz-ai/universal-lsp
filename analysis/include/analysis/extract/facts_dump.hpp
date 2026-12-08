// FileFacts as stable, diff-friendly text: one line per fact, positions as
// 1-based `line:col` (byte columns). The golden tests compare this; a reviewer
// reads its diff in the PR to see what an extraction change did.
#ifndef ULSP_ANALYSIS_EXTRACT_FACTS_DUMP_HPP
#define ULSP_ANALYSIS_EXTRACT_FACTS_DUMP_HPP

#include "analysis/extract/file_facts.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

/// `source` is the text `facts` was extracted from (signatures and docs are
/// spans into it).
std::string dump(const FileFacts& facts, std::string_view source);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_FACTS_DUMP_HPP
