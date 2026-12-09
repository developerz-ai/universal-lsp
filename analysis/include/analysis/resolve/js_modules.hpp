// Project-aware TypeScript and JavaScript module lookup over an indexed file set.
#ifndef ULSP_ANALYSIS_RESOLVE_JS_MODULES_HPP
#define ULSP_ANALYSIS_RESOLVE_JS_MODULES_HPP

#include "analysis/resolve/types.hpp"

#include <functional>
#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

class ProjectConfig;
using ModuleFileLookup = std::function<std::optional<FileId>(std::string_view)>;

struct JsModule {
    std::optional<FileId> file;
    bool external = false;
};

JsModule js_module(std::string_view importer, std::string_view spec, const ModuleFileLookup& lookup,
                   const ProjectConfig* config);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_JS_MODULES_HPP
