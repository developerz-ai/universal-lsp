// What a rename says of other things that have the new name, and which of them stop it.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/rename_symbol.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace ulsp::mcp::detail {

struct TakenName {
    /// How many are proven to hide the symbol or to be hidden by it, and are not on a line that
    /// `keep` names by itself: the code would mean something else, so nothing is written.
    std::size_t stops = 0;
    /// All of them, those that may stand beside it, and the files that were not read for one, with
    /// what to do; "" for nothing.
    std::string lines;
};

/// What is called `params.new_name` beside `nodes`, the symbol and what is renamed with it (index/
/// taken_beside.hpp), and in sight of `places`, where the symbol is to be given it (index/
/// taken_names.hpp).
TakenName taken_name(const ToolEnv& env, const RenameParams& params,
                     std::span<const std::uint32_t> nodes,
                     std::span<const indexer::SitePlace> places);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP
