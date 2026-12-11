// `ulsp sg <pattern> --rewrite <template>` (plan 101 slice 21, F4): every
// match of a structural pattern replaced by a template whose `$X` are the
// match's bindings. Pure: the caller reads the file, previews the diff
// (`--dry-run`), refuses a result that adds parse errors, and writes.
#ifndef ULSP_ENGINE_EDIT_STRUCTURAL_REWRITE_HPP
#define ULSP_ENGINE_EDIT_STRUCTURAL_REWRITE_HPP

#include "engine/edit/text_edit.hpp"
#include "engine/index/structural.hpp"

#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::edit {

/// One edit per match, in document order; a match nested in an earlier one
/// is left alone (rewrite again to reach it). Throws indexer::PatternError
/// when `replacement` names a `$X` the pattern does not bind, or holds a
/// `$$$` run — runs are not captured, so they cannot be substituted.
std::vector<TextEdit> structural_rewrite(const indexer::StructuralPattern& pattern,
                                         std::string_view replacement, std::string_view text,
                                         const std::stop_token& stop);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_STRUCTURAL_REWRITE_HPP
