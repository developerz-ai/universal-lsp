// What a rename says of the new name: that other things have it, that it makes something else of
// the definition, and which of that stops it.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/rename_symbol.hpp"

#include <span>
#include <string>

namespace ulsp::mcp::detail {

struct TakenName {
    /// Why nothing is written, for the summary: something is proven to hide the symbol or to be
    /// hidden by it, or the name says more than what the definition is called (indexer::new_name),
    /// and no line of `keep` by itself says that this is meant. Or a file was not read for that,
    /// and `keep` does not list it. "" where nothing stops it.
    std::string reason;
    /// The last is all there is of it: the same call finds more time for it.
    bool ask_again = false;
    /// All of that, what may stand beside the symbol, and the files that were not read for one,
    /// with what to do; "" for nothing.
    std::string lines;
};

/// What `params.new_name` makes of the first of `family`, and what is called so beside those, the
/// symbol and what is renamed with it (indexer::taken_beside), and in sight of `places`, where the
/// symbol is to be given it (indexer::taken_names).
TakenName taken_name(const ToolEnv& env, const RenameParams& params,
                     const indexer::NameFamily& family, std::span<const indexer::SitePlace> places);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_TAKEN_HPP
