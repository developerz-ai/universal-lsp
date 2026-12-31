#include "edit/workspace_links.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"

#include <algorithm>
#include <cstddef>
#include <system_error>
#include <utility>

namespace ulsp::edit::detail {

WorkspaceLinks read_links(const std::filesystem::path& root, const std::function<bool()>& expired) {
    namespace fs = std::filesystem;
    WorkspaceLinks out;
    std::error_code ec;
    const auto options = fs::directory_options::skip_permission_denied;
    for (fs::recursive_directory_iterator each(root, options, ec), end; !ec && each != end;
         each.increment(ec)) {
        if (expired && expired()) {
            out.unread = true;
            return out;
        }
        std::error_code ignored;
        const auto kind = each->symlink_status(ignored).type();
        if (kind == fs::file_type::directory) {
            const auto name = core::path_to_utf8(each->path().filename());
            if (name == ".git" || name == "node_modules") {
                each.disable_recursion_pending();
            } else if (is_staging(each->path().filename())) {
                each.disable_recursion_pending();
                out.stagings.push_back(core::path_to_utf8(each->path().lexically_relative(root)));
            }
        }
        if (kind != fs::file_type::symlink) {
            continue;
        }
        const auto target = fs::read_symlink(each->path(), ignored);
        const auto leads =
            target.is_absolute()
                ? target.lexically_relative(root)
                : (each->path().parent_path() / target).lexically_relative(root).lexically_normal();
        auto to = core::path_to_utf8(leads);
        while (to.ends_with('/')) { // `../common/`
            to.pop_back();
        }
        if (!ignored && !to.empty() && to != ".." && !to.starts_with("../")) {
            out.all.push_back({core::path_to_utf8(each->path().lexically_relative(root)),
                               to == "." ? std::string{} : std::move(to),
                               core::path_to_utf8(target)});
        }
    }
    return out;
}

std::optional<std::string> behind_link(const std::vector<WorkspaceLink>& links, std::string path) {
    constexpr std::size_t deepest = 8; // of links that lead to links, which may go round
    bool through = false;
    for (std::size_t i = 0; i < deepest; ++i) {
        const auto link = std::ranges::find_if(links, [&](const WorkspaceLink& each) {
            return path.starts_with(each.path) &&
                   (path.size() == each.path.size() || path[each.path.size()] == '/');
        });
        if (link == links.end()) {
            return through ? std::optional(std::move(path)) : std::nullopt;
        }
        auto rest = path.substr(link->path.size());
        path = link->to.empty() && !rest.empty() ? rest.substr(1) : link->to + rest;
        through = true;
    }
    return std::nullopt;
}

} // namespace ulsp::edit::detail
