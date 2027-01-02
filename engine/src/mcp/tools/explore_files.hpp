// What `explore` says of the files its query names, where they have no symbol to rank: one that was
// not read, one that defines nothing. And of the words that name nothing here.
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

/// The name here that `spec`, which names nothing, is a slip or two of the keys away from, with as
/// much of what holds it as `spec` has: `Till.open`, of `Till.opne`. nullopt: none is that near.
std::optional<std::string> near_name(const indexer::IndexSnapshot& snap, std::string_view spec);

/// For the summary, each "" for none. A question is answered by the words it has that mean
/// something here: which did not. The text of the code is not among what was looked at, but for
/// files that the question names.
std::string unknown_words(const indexer::ExploreRanking& ranking);

/// The terms that name nothing here, each with the name it may be a slip of.
std::string unmatched_terms(const indexer::IndexSnapshot& snap,
                            const indexer::ExploreRanking& ranking);

/// Names asked for that no symbol has, and where a file that was asked about writes each.
std::string written_words(const indexer::IndexSnapshot& snap,
                          const indexer::ExploreRanking& ranking);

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
