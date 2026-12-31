// The edits of a move that its caller asked to leave out (`keep`).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_KEPT_EDITS_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_KEPT_EDITS_HPP

#include "engine/edit/move_plan.hpp"
#include "engine/index/index_snapshot.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstddef>

namespace ulsp::mcp::detail {

/// Takes the edits out of `plan` that are where `keep` names a place, and says how many. Each file
/// is read once, however many of its lines an edit is on.
std::size_t leave_kept(const indexer::IndexSnapshot& snap, const Keep& keep, edit::MovePlan& plan);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_KEPT_EDITS_HPP
