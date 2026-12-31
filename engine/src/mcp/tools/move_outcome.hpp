// What an answer says of a move that was made, or was to be, beside its plan: what stays, what
// somebody else did meanwhile, and how far it came.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_OUTCOME_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_OUTCOME_HPP

#include "engine/edit/move_files.hpp"
#include "engine/render/text_frame.hpp"

#include <filesystem>
#include <span>
#include <string>

namespace ulsp::mcp::detail {

/// Adds to `f`, the answer to a move that is made, what it did not do as its plan says. It is no
/// success any more where the file is at two places, or at none.
void say_of_move(render::Frame& f, const std::filesystem::path& root, const edit::MoveOutcome& done,
                 std::span<const edit::FileMove> moves);

/// An apply that did not get to its end, with what was and what was not done. `target`: `a → b`;
/// `paths`: of the files that were to be edited, from the root.
render::Frame unfinished_move(const std::filesystem::path& root, const std::string& target,
                              const edit::MoveOutcome& done, std::span<const edit::FileMove> moves,
                              std::span<const std::string> paths);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_MOVE_OUTCOME_HPP
