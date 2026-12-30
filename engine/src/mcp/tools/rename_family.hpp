// What `rename` says of the methods that are renamed together (index/name_family.hpp).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_FAMILY_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_FAMILY_HPP

#include "engine/index/name_family.hpp"

#include <cstddef>
#include <string>

namespace ulsp::mcp::detail {

/// The others of the family, a line each; "" for none. The first `proven` of its nodes are, and
/// whoever asks said it of the rest (indexer::take_in).
std::string renamed_with_it(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                            std::size_t proven);

/// The bases that are not indexed and may declare the method, a line each with one that has it, and
/// where they stop the rename (`blocked`) how to go on; "" for none.
std::string outside_lines(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                          bool blocked);

/// Why such a base stops a rename, for its summary; "" for none.
std::string outside_reason(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_FAMILY_HPP
