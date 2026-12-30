// What an answer to a moved path says beside its diff: what stops it, and what nobody wrote.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_NOTES_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_NOTES_HPP

#include "engine/edit/move_plan.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace ulsp::mcp::detail {

/// `src/a.ts:3`.
std::string place_of(const indexer::IndexSnapshot& snap, const edit::OpenImport& each);

/// `open`: those of the plan's that the caller does not keep, and `kept` how many he does. It
/// leaves room in the answer for some of the diff, however much there is to tell.
std::string move_notes(const indexer::IndexSnapshot& snap, const edit::MovePlan& plan,
                       const std::vector<const edit::OpenImport*>& open, std::size_t kept);

/// How many places are named that are nobody's edit yet, and stop nothing.
std::size_t to_look_at(const edit::MovePlan& plan);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_NOTES_HPP
