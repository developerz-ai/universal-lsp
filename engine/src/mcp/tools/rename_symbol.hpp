// The rename of one symbol, once it is known which (rename.cpp).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_SYMBOL_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_SYMBOL_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/render/text_frame.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstddef>
#include <string>

namespace ulsp::mcp::detail {

struct RenameParams {
    std::string spec;
    std::string new_name;
    std::string bare; // what that is called: `class` of `@class` (indexer::rename_identity)
    bool apply = false;
    bool allow_heuristic = false;
    Keep keep;
    /// Test seam (edit::ReplaceFault).
    edit::ReplaceFault fault{};
};

/// The most uses of a name that a rename looks for which no edge explains, unless whoever asks says
/// what they are.
inline constexpr std::size_t rename_limit = 5000;

/// Its diff and what it leaves; written where `params` asks for it and nothing stops it.
render::Frame rename_symbol(const ToolEnv& env, const RenameParams& params,
                            analysis::index::Row row);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_SYMBOL_HPP
