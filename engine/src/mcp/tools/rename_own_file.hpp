// A type or a module that a file is called after: once the one has another name, so has the other
// to have.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <string>

namespace ulsp::mcp::detail {

struct OwnFile {
    std::uint32_t file = 0; // index into the snapshot's files
    std::string to;         // the path that it has to have; "" where it may stay what it is
};

/// What the file that is called after `row` has to be once that is called `new_name`: no compiler
/// takes Java's `public class Chest` of a Till.java, nor finds the `mod heading;` of Rust in a
/// title.rs. The file of `row` itself where none has to move.
OwnFile own_file_after(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                       const std::string& new_name);

/// That the file of `row` has to be renamed too, and is not: an autoloader finds it by its name.
/// Rails' by the rules of the plugin (indexer::loaded_by_its_file), PHP's by those of a project,
/// which are not read. Or that of Rust's module, with the folder of those in it. "" where it need
/// not.
std::string own_file_line(const indexer::IndexSnapshot& snap, analysis::index::Row row);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP
