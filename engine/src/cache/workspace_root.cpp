#include "engine/cache/workspace_root.hpp"

#include "engine/cache/marker.hpp"
#include "engine/core/path_encoding.hpp"

#include <system_error>

namespace ulsp::cache {

namespace fs = std::filesystem;

std::string WorkspaceRoot::note() const {
    switch (by) {
    case By::itself:
        return {};
    case By::index:
        return "the workspace is " + core::path_to_utf8(root) +
               ", the nearest directory above with an index";
    case By::repository:
        return "the workspace is " + core::path_to_utf8(root) + ", the top of this repository";
    }
    return {};
}

WorkspaceRoot workspace_root_of(const fs::path& dir,
                                const std::function<bool(const fs::path&)>& owned) {
    using By = WorkspaceRoot::By;
    std::error_code ec;
    const fs::path start = fs::weakly_canonical(dir, ec);
    if (ec || !fs::exists(start, ec)) {
        return {dir, By::itself}; // whoever opens it says what is wrong with it
    }
    for (fs::path at = start; at == start || owned(at); at = at.parent_path()) {
        const auto is = [&](By by) { return WorkspaceRoot{at, at == start ? By::itself : by}; };
        if (fs::is_regular_file(fs::symlink_status(marker_path(at), ec))) {
            return is(By::index);
        }
        const auto git = fs::symlink_status(at / ".git", ec);
        if (fs::is_directory(git) || fs::is_regular_file(git)) {
            return is(By::repository);
        }
        if (!at.has_relative_path()) {
            break;
        }
    }
    return {start, By::itself};
}

} // namespace ulsp::cache
