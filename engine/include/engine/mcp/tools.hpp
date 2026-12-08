// The engine-level MCP tool: `status`. The tools that answer from an index
// (explore, search, ...) are in engine/mcp/code_tools.hpp. Names and
// parameters are a public contract (ADR 0012).
#ifndef ULSP_ENGINE_MCP_TOOLS_HPP
#define ULSP_ENGINE_MCP_TOOLS_HPP

#include "engine/core/clock.hpp"
#include "engine/mcp/server.hpp"

#include <functional>
#include <string>

namespace ulsp::mcp {

/// Index lines `status` appends (state, counts, epoch, pending, watch,
/// memory). Throws `core::Error` when the index is unusable: the call then
/// answers `isError` with the cause and the fix.
using StatusSource = std::function<std::string()>;

/// `status`: engine version and uptime since the tool was made (≈ process
/// start), then whatever `index` reports; empty `index`: the engine alone.
ToolSpec status_tool(const core::Clock& clock, StatusSource index = {});

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_TOOLS_HPP
