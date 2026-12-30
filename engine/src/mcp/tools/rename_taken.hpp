// What a rename says of another thing that has the new name.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "mcp/tools/common.hpp"

#include <span>
#include <string>

namespace ulsp::mcp::detail {

/// What is called `new_name` beside the definition `row`, and in sight of `places`, where the
/// symbol is to be given it (index/taken_names.hpp), and the files of those that were not read for
/// it. "" for nothing.
std::string taken_lines(const ToolEnv& env, indexer::Row row, const std::string& new_name,
                        std::span<const indexer::SitePlace> places);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP
