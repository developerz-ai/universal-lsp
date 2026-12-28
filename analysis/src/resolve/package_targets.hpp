// The files that a name of a package.json may stand for: a value of its `exports` or `imports`,
// read in the order in which Node reads it.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_TARGETS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_TARGETS_HPP

#include "analysis/resolve/project_config.hpp"

#include <vector>

struct yyjson_val;

namespace ulsp::analysis::resolve {

/// Every target in `v` that an import can come to, as the document spells it: those under no
/// condition of the project's own first.
std::vector<PackageTarget> package_targets(yyjson_val* v);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_TARGETS_HPP
