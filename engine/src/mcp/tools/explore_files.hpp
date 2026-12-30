// What `explore` says of the files its query names, where they have no symbol to rank: one that was
// not read, one that defines nothing.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_FILES_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_FILES_HPP

#include "engine/index/explore_rank.hpp"
#include "engine/mcp/code_tools.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace ulsp::mcp::detail {

/// The line that names those of `files` that were not read, and why; "" when all were.
std::string not_read(const indexer::IndexSnapshot& snap, std::span<const std::uint32_t> files);

/// The answer about ExploreRanking::files where none of them defines a symbol: what is in them, or
/// why nobody knows. `head`: what every answer to the query opens with.
render::Frame about_files(const ToolEnv& env, std::span<const std::uint32_t> files,
                          std::string head, std::size_t budget);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_FILES_HPP
