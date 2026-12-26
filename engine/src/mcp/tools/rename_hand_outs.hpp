// The other end of a name that a file hands out: `module.exports = { open }` for a rename of
// `open` that writes `m.open()` in who imports it (indexer::handed_out).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_HAND_OUTS_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_HAND_OUTS_HPP

#include "engine/index/name_family.hpp"
#include "mcp/tools/rename_accessors.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {

struct RenamedKeys {
    /// HandedOut::follows, by file and offset: the new name alone is written there.
    std::set<std::pair<std::uint32_t, std::uint32_t>> along;
    std::vector<indexer::NameUse> stays;
};

/// Puts among `sites` (by file, then offset) the keys that go along, takes out those that stay, and
/// leaves no use proven that comes from a file which hands the name out in no way known. Nothing
/// when `text` has none of a file: it drifted.
std::optional<RenamedKeys> follow_hand_outs(const indexer::IndexSnapshot& snap, std::uint32_t node,
                                            bool allowed, const Keep& keep,
                                            const indexer::NameScan& scan, const TextOf& text,
                                            std::vector<RenameSite>& sites);

/// `the name it is handed out by, which stays, ...` and the places; "" for none.
std::string stays_lines(const indexer::IndexSnapshot& snap,
                        const std::vector<indexer::NameUse>& stays);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_HAND_OUTS_HPP
