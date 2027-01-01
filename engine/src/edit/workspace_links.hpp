// The symbolic links of a workspace. The index follows none, so what is reached through one has no
// edge, and a move asks the disk.
#ifndef ULSP_ENGINE_SRC_EDIT_WORKSPACE_LINKS_HPP
#define ULSP_ENGINE_SRC_EDIT_WORKSPACE_LINKS_HPP

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::edit::detail {

struct WorkspaceLink {
    std::string path;
    std::string to;   // what it leads to, workspace-relative
    std::string said; // the same as the link has it
};

struct WorkspaceLinks {
    std::vector<WorkspaceLink> all; // those that lead to something of the workspace
    /// The directories that a write was staged in.
    std::vector<std::string> stagings;
    bool unread = false; // the time was up before the last directory, or one cannot be read
};

/// Not those in node_modules: whoever fills it makes them again.
WorkspaceLinks read_links(const std::filesystem::path& root, const std::function<bool()>& expired);

/// Where `path` is that goes through one of `links`: `common/till` for `shared/till`. nullopt: it
/// goes through none.
std::optional<std::string> behind_link(const std::vector<WorkspaceLink>& links, std::string path);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_WORKSPACE_LINKS_HPP
