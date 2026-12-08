// A unified diff of one file's before/after, for `--dry-run`. Install edits are
// one contiguous change per file, so one hunk (common prefix and suffix
// trimmed) is exact, not an approximation.
#ifndef ULSP_ENGINE_INSTALL_DIFF_HPP
#define ULSP_ENGINE_INSTALL_DIFF_HPP

#include <string>
#include <string_view>

namespace ulsp::install {

/// `--- label` / `+++ label` and one `@@` hunk with up to 3 lines of context;
/// empty when the texts are equal.
std::string unified_diff(std::string_view label, std::string_view before, std::string_view after);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_DIFF_HPP
