// The move that a `rename` of a path asks for, once it is known which path goes where
// (rename_path.hpp): planned, shown, and written.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_PATH_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_PATH_HPP

#include "mcp/tools/rename_path.hpp"

#include <string>

namespace ulsp::mcp::detail {

/// `from` and `to` are paths below the root, as the index spells them; `asked` has the rest.
render::Frame move_path(const ToolEnv& env, const PathRename& asked, std::string from,
                        std::string to);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_PATH_HPP
