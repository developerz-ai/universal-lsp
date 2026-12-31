// Sass: `@use "theme/colors"` is theme/colors.scss or theme/_colors.scss, a partial, which most
// sheets that are used are. Where neither is there it is what theme/colors/ has as an index:
// _index.scss or index.scss. The plugin's table says the first of each. Where both of a pair are
// there Sass says that it is not clear which, and takes none. A name with its ending,
// `colors.scss`, is of a file or of its partial, and never of a directory (Dart Sass's
// resolveImportPath).
#include "imports.hpp"
#include "paths.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve::detail {

ImportResolution or_partial(ImportResolution found, const ImportRequest& r, const FileSet& files) {
    const auto name = paths::basename(r.spec);
    if (name.empty() || name.starts_with('_') || name.starts_with('.')) {
        return found;
    }
    const bool ended = name.ends_with(".scss") || name.ends_with(".sass");
    // By the table a file is before the index of a directory.
    auto index = std::exchange(found.targets, {});
    if (!ended && !index.empty() && paths::basename(files.path(index.front())) != "_index.scss") {
        found.targets.push_back(index.front());
    }
    const std::string dir(paths::dirname(r.spec));
    const auto partial = "_" + std::string(name) + (ended ? "" : ".scss");
    if (r.named_stems != nullptr) {
        r.named_stems->emplace_back(paths::stem(partial)); // no stem of the spec has the `_`
    }
    const auto look = [&](const std::string& path) {
        if (const auto at = paths::join(paths::dirname(r.importer), path)) {
            add_if(files, *at, found.targets);
        }
    };
    if (ended) {
        look(std::string(r.spec));
    }
    look(dir.empty() ? partial : dir + "/" + partial);
    if (found.targets.empty() && !ended) {
        found.targets = std::move(index);
        look(std::string(r.spec) + "/index.scss");
    }
    found.perhaps = found.targets.size() > 1;
    found.external = found.targets.empty();
    return found;
}

} // namespace ulsp::analysis::resolve::detail
