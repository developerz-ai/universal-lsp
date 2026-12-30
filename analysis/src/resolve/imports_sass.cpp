// Sass: `@use "theme/colors"` is theme/colors.scss, theme/colors/_index.scss, or
// theme/_colors.scss, a partial, which most sheets that are used are. The plugin's table says the
// first two.
#include "imports.hpp"
#include "paths.hpp"

#include <string>
#include <utility>

namespace ulsp::analysis::resolve::detail {

ImportResolution or_partial(ImportResolution found, const ImportRequest& r, const FileSet& files) {
    const auto name = paths::basename(r.spec);
    if (!found.targets.empty() || name.empty() || name.starts_with('_') || name.starts_with('.')) {
        return found;
    }
    const std::string dir(paths::dirname(r.spec));
    const bool whole = name.ends_with(".scss");
    const auto partial = "_" + std::string(name) + (whole ? "" : ".scss");
    if (r.named_stems != nullptr) {
        r.named_stems->emplace_back(paths::stem(partial)); // no stem of the spec has the `_`
    }
    if (const auto path =
            paths::join(paths::dirname(r.importer), dir.empty() ? partial : dir + "/" + partial)) {
        add_if(files, *path, found.targets);
    }
    found.external = found.targets.empty();
    return found;
}

} // namespace ulsp::analysis::resolve::detail
