// The files that a name of a package.json may stand for: a value of its `exports` or `imports`.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_TARGETS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_TARGETS_HPP

#include "analysis/resolve/project_config.hpp"

#include <vector>

struct yyjson_val;

namespace ulsp::analysis::resolve {

/// The targets in `v` that an import can come to, as the document spells them and in its order.
std::vector<PackageTarget> package_targets(yyjson_val* v);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PACKAGE_TARGETS_HPP
