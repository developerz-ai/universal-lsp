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

/// The line that names the files of ExploreRanking::unsearched, and why; "" for none.
std::string not_searched(const indexer::IndexSnapshot& snap,
                         std::span<const indexer::UnsearchedFile> files);

/// A line for each file of ExploreRanking::absent, with what leaves it out, and a blank one after
/// them; "" for none.
std::string not_indexed(const indexer::IndexSnapshot& snap,
                        std::span<const indexer::AbsentFile> files);

/// The answer about them where the query names nothing else that is here. `head`: what every answer
/// to it opens with. `again`: the call that asked.
render::Frame absent_files(const indexer::IndexSnapshot& snap,
                           std::span<const indexer::AbsentFile> files, std::string head,
                           const render::Call& again, std::size_t budget);

/// The answer about ExploreRanking::files where none of them defines a symbol: how they begin and
/// the lines around ExploreRanking::said, or why nobody knows. `head`: what every answer to the
/// query opens with. `max_files`: whose text is shown at most.
render::Frame about_files(const ToolEnv& env, const indexer::ExploreRanking& ranking,
                          std::string head, std::size_t budget, std::size_t max_files);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_FILES_HPP
