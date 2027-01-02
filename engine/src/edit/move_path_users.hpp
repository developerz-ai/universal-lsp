#ifndef ULSP_ENGINE_EDIT_MOVE_PATH_USERS_HPP
#define ULSP_ENGINE_EDIT_MOVE_PATH_USERS_HPP

#include "analysis/resolve/project_config.hpp"
#include "engine/edit/move_plan.hpp"

namespace ulsp::edit::detail {

/// Cook a relative JS specifier only when its escapes and URL meaning are unambiguous.
std::optional<std::string> cooked_script_path(std::string_view raw);

struct PathUsers {
    const std::filesystem::path& root;
    const std::vector<PathMove>& moves;
    const MoveSources& sources;
    MovePlan& plan;
    std::size_t bytes = 0;

    bool stopped() const;
    bool refuse(std::string_view path, std::size_t line, const std::string& reason);
    /// Read a workspace-owned file, charging its preimage against the shared operation budget.
    std::optional<std::string> read(std::string_view path);

    std::string after(std::string_view path) const { return path_after(moves, path); }
};

bool read_ts_configs(PathUsers& users, const std::vector<std::string>& seeds,
                     analysis::resolve::ProjectConfig& before,
                     analysis::resolve::ProjectConfig& after);

void read_path_users(PathUsers& users, analysis::resolve::ProjectConfig& before,
                     analysis::resolve::ProjectConfig& after);

} // namespace ulsp::edit::detail
#endif
