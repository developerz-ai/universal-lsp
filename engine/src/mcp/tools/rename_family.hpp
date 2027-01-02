// What `rename` says of the methods that are renamed together (index/name_family.hpp).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_FAMILY_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_FAMILY_HPP

#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/mcp/tool_env.hpp"
#include "mcp/tools/rename_symbol.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {

/// The others of the family, a line each; "" for none. The first `proven` of its nodes are, and
/// whoever asks said it of the rest (indexer::take_in).
std::string renamed_with_it(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                            std::size_t proven);

/// The definitions that are renamed, by file and offset, each with its line.
using DefinitionLines = std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t>;
/// That of the one that was asked for.
inline constexpr std::uint32_t kOwnLine = 0;

/// Those of the others that `keep` names: what overrides it is renamed with it, wherever that
/// stands. "" when it names none.
std::string renamed_all_the_same(const indexer::IndexSnapshot& snap,
                                 const DefinitionLines& definitions, const Keep& keep);

/// The bases that are not indexed and may declare the method, a line each with one that has it, and
/// where they stop the rename (`blocked`) how to go on; "" for none.
std::string outside_lines(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                          bool blocked);

/// Why such a base stops a rename, for its summary; "" for none.
std::string outside_reason(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family);

/// What `scan` finds of the name of `family`, which has `node` and is to be renamed with every
/// other definition that may be its own (RenameParams::allow_heuristic): those are taken in, and
/// what they ask for is looked for again, till there is none left. Cut short where the time is up;
/// the same call sent again goes on with that round.
indexer::NameUses uses_in_rounds(const ToolEnv& env, const RenameParams& params, std::uint32_t node,
                                 indexer::NameFamily& family, const indexer::NameScan& scan);

/// Whether `rows` are one symbol: a C/C++ function's declarations, the definitions a type is
/// written in. One that only may be is too: the rename lists it.
bool are_one(const ToolEnv& env, const std::vector<indexer::Row>& rows, std::size_t scan_limit);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_FAMILY_HPP
