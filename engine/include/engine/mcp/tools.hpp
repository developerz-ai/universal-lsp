// The MCP tools, one factory per tool (sources: engine/src/mcp/tools/).
// Names and parameters are a public contract (ADR 0012).
#ifndef ULSP_ENGINE_MCP_TOOLS_HPP
#define ULSP_ENGINE_MCP_TOOLS_HPP

#include "engine/core/clock.hpp"
#include "engine/mcp/server.hpp"

namespace ulsp::mcp {

/// `status`: engine version and uptime since the tool was made (≈ process start).
/// Index state, tiers and pending counts join it as their slices land.
ToolSpec status_tool(const core::Clock& clock);

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_TOOLS_HPP
