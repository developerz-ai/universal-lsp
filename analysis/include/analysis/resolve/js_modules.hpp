// TypeScript and JavaScript relative module lookup over an indexed file set.
#ifndef ULSP_ANALYSIS_RESOLVE_JS_MODULES_HPP
#define ULSP_ANALYSIS_RESOLVE_JS_MODULES_HPP

#include "analysis/resolve/types.hpp"

#include <functional>
#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

using ModuleFileLookup = std::function<std::optional<FileId>(std::string_view)>;

/// Resolve a relative module using the same extension and index rules as the
/// analysis resolver. Bare specifiers require project configuration.
std::optional<FileId> js_relative_module(std::string_view importer, std::string_view spec,
                                         const ModuleFileLookup& lookup);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_JS_MODULES_HPP
