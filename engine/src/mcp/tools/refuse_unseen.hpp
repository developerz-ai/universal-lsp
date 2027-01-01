// The refusal of a write that no list of uses speaks against, and something else does
// (index/mutation_safety.hpp).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_REFUSE_UNSEEN_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_REFUSE_UNSEEN_HPP

#include "mcp/tools/write_plan.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::mcp::detail {

/// For a rename of the nodes `family` to `new_name`, or without one for taking them away. Nullopt:
/// nothing that is known stands against it.
std::optional<render::Frame> refuse_unseen(const ToolEnv& env, const WriteRequest& request,
                                           std::span<const std::uint32_t> family,
                                           std::optional<std::string_view> new_name);

/// For the edits of a rename, which are put in order, with the escape that stands before a name:
/// where one of them leaves no name in its place, or a word that the language has for itself.
std::optional<render::Frame> refuse_broken(const ToolEnv& env, WriteRequest& request);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_REFUSE_UNSEEN_HPP
