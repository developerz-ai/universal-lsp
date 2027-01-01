// What a `rename` writes where a module is named by less than its whole name: `Till.open(1)` below
// `alias Shop.Desk.Till`, `{Low, Till}` behind `Shop.Desk` (index/module_spellings.hpp).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_MODULES_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_MODULES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "mcp/tools/rename_accessors.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp/tools/rename_symbol.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {

/// Puts them into `found` when `node` is a module: they say what stands there, whatever an edge or
/// the text has said of the place. But for the lines that `keep` has, those that no edit of the
/// name says go to `otherwise`, with what names a namespace by its end (`Desk\Till`, index/
/// name_modules.cpp), and those where the new name is something else already to `hidden`.
/// `searched`: the search for the name came to its end; where the time cut that short nothing is
/// written, and nothing read here. Once it did, all of them are read, whatever that takes: the
/// others alone would break the code. False when the text of a file with one is null.
bool spell_modules(const ToolEnv& env, const RenameParams& params, std::uint32_t node,
                   bool searched, const TextOf& text, SitesByPlace& found,
                   std::vector<indexer::NameUse>& otherwise, std::vector<indexer::NameUse>& hidden);

/// Where the new name is something else, and what to do then; "" for none.
std::string hidden_lines(const indexer::IndexSnapshot& snap,
                         const std::vector<indexer::NameUse>& hidden, std::string_view new_name);

/// Why `count` of them stop a rename, for its summary.
std::string hidden_reason(std::size_t count, std::string_view new_name);

/// That `new_name` takes the module `row` out of what its name says it is in; "" where it does not.
std::string whole_name_line(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                            const std::string& new_name);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_MODULES_HPP
