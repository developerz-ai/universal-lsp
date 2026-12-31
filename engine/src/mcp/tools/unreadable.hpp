// What cannot be read (IndexStatus::unreadable) stops a write: what is in there may use what is
// renamed, moved or deleted, and would be left as it is. `keep` passes it, as it passes a use that
// may stay.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_UNREADABLE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_UNREADABLE_HPP

#include "engine/index/unread_files.hpp"
#include "mcp/tools/write_plan.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {

/// Those of `paths` that `keep` does not list.
std::vector<indexer::UnreadFile> not_kept(std::span<const indexer::UnreadFile> paths,
                                          const Keep& keep);

/// `1 path cannot be read, and may import it`, for a summary; "" for none.
std::string unreadable_reason(std::span<const indexer::UnreadFile> paths, std::string_view may);

/// That, with the paths, why each cannot be read, and what to do; "" for none.
std::string unreadable_lines(std::span<const indexer::UnreadFile> paths, std::string_view may);

/// `paths` with their reasons under `heading`, the first few; "" for none.
std::string path_lines(std::span<const indexer::UnreadFile> paths, std::string_view heading);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_UNREADABLE_HPP
