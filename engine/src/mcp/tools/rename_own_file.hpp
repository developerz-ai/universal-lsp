// A type that its file is called after: once the one has another name, so has the other to have.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP

#include "engine/index/index_snapshot.hpp"

#include <string>

namespace ulsp::mcp::detail {

/// The path that the file of `row` has to have once that is called `new_name`: no compiler takes
/// Java's `public class Chest` of a Till.java. "" where it may stay what it is.
std::string own_file_after(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                           const std::string& new_name);

/// That the file of `row` has to be renamed too, and is not: an autoloader finds it by its name.
/// Rails' by the rules of the plugin (indexer::loaded_by_its_file), PHP's by those of a project,
/// which are not read. "" where it need not.
std::string own_file_line(const indexer::IndexSnapshot& snap, analysis::index::Row row);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP
