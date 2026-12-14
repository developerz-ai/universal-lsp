// A save that only shifts text: a comment or a blank line added, removed or
// reworded. Every declaration and use is what it was, in the order it was, so
// no reference in this file or any other resolves differently.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_SHIFTED_FACTS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_SHIFTED_FACTS_HPP

#include "analysis/extract/file_facts.hpp"

namespace ulsp::analysis::resolve {

/// `after` is `before` with everything past one point moved by one distance.
/// False when that cannot be told cheaply: a caller then resolves again.
bool only_shifted(const extract::FileFacts& before, const extract::FileFacts& after);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_SHIFTED_FACTS_HPP
