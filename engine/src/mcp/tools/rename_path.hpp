// `rename` of a path: a file or a directory goes elsewhere, and every import that led to it is
// written so that it still does (engine/edit/move_plan.hpp). One tool for both, as a second one
// would cost every session the reading of it.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_PATH_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_PATH_HPP

#include "mcp/tools/write_plan.hpp"

#include <optional>
#include <string>

namespace ulsp::mcp::detail {

struct PathRename {
    std::string from; // as the caller wrote both
    std::string to;
    bool apply = false;
    Keep keep{{}};
};

/// The answer, or nullopt when `from` names no path: then it is a symbol's name.
std::optional<render::Frame> rename_path(const ToolEnv& env, const PathRename& asked);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_PATH_HPP
