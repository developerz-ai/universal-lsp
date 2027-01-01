// A type or a module that a file is called after: once the one has another name, so has the other
// to have.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP

#include "engine/index/index_snapshot.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstdint>
#include <string>

namespace ulsp::mcp::detail {

struct OwnFile {
    std::uint32_t file = 0; // index into the snapshot's files
    std::string to;         // the path that it has to have; "" where it may stay what it is
    /// Why nothing is written, for the summary: Rust's module has to have more renamed than that
    /// one file, its folder too or another `mod`, and without that nothing compiles. "" where
    /// nothing stops it, or the line of the definition in `keep` says that whoever asks does the
    /// rest.
    std::string reason;
    /// That the file has to be renamed too, and is not: what stops it, or an autoloader finds the
    /// file by its name. Rails' by the rules of the plugin (indexer::loaded_by_its_file), PHP's by
    /// those of a project, which are not read. "" where it need not.
    std::string lines;
};

/// What the file that is called after `row` has to be once that is called `new_name`: no compiler
/// takes Java's `public class Chest` of a Till.java, nor finds the `mod heading;` of Rust in a
/// title.rs. The file of `row` itself where none has to move.
OwnFile own_file_after(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                       const std::string& new_name, const Keep& keep);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OWN_FILE_HPP
