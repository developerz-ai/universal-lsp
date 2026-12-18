// C and C++ include resolution.
#include "imports.hpp"
#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve::detail {

ImportResolution resolve_c(const ImportRequest& r, const FileSet& files,
                           const ProjectConfig& config) {
    ImportResolution out;
    out.wildcard = true;
    const auto searches = config.include_dirs_for(r.importer);
    const auto local = !r.angled ? paths::join(paths::dirname(r.importer), r.spec) : std::nullopt;
    if (searches.empty()) {
        if (local) {
            add_if(files, *local, out.targets);
        }
    } else {
        for (const auto& dirs : searches) {
            bool found = false;
            const bool uncertain_includer = std::ranges::any_of(
                dirs, [](const auto& dir) { return dir.kind == IncludeKind::uncertain_includer; });
            if (local && files.find(*local)) {
                if (uncertain_includer) {
                    out.targets.clear();
                    out.external = true;
                    return out;
                }
                add_if(files, *local, out.targets);
                continue;
            }
            for (const auto& dir : dirs) {
                if (dir.kind == IncludeKind::uncertain_includer) {
                    continue;
                }
                if (r.angled && dir.kind == IncludeKind::quote) {
                    continue;
                }
                if (dir.path == "/") {
                    break; // An unindexed root could shadow any subsequent match.
                }
                if (const auto p = paths::join(dir.path, r.spec); p && files.find(*p)) {
                    add_if(files, *p, out.targets);
                    found = true;
                    break;
                }
            }
            if (!found) {
                out.targets.clear();
                out.external = true;
                return out;
            }
        }
    }
    // Import edges are materialized as certain. Do not expose either target
    // when compile entries disagree about which header this include names.
    if (out.targets.size() > 1) {
        out.targets.clear();
        return out;
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
