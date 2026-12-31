// What an earlier `rename` of a path had begun when its process was killed.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_STOPPED_MOVE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_STOPPED_MOVE_HPP

#include "mcp/tools/common.hpp"

#include <optional>
#include <string>

namespace ulsp::mcp::detail {

/// Ends it: its files that were out of their places go, or are put back. The answer, if that is all
/// there is to do or something has to be indexed first; "applied" only where the declarations that
/// go with a script are gone from their old place too. Both paths are workspace-relative.
std::optional<render::Frame> end_stopped_call(const ToolEnv& env, const std::string& from,
                                              const std::string& to);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_STOPPED_MOVE_HPP
