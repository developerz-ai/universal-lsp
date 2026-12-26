// The uses of a renamed symbol by an accessor of another language: Java's `cart.getSize()` of
// Kotlin's `size`. Proven, and none of them spells the name, so `rename` cannot write them: it
// stops until `keep` says that they are edited in the same change.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_ACCESSORS_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_ACCESSORS_HPP

#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {

/// The text of a file as it is on disk; null when that is not what was indexed.
using TextOf = std::function<const std::string*(std::uint32_t file)>;

/// Those of the whole family that `keep` does not cover: the ones with an edge, and of `uses` those
/// that a search found. Nullopt when the text of a file with one is null.
std::optional<std::vector<indexer::NameUse>>
accessors_to_edit(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                  const indexer::NameUses& uses, const Keep& keep, const TextOf& text);

/// Where they are, and what to do with them; "" for none.
std::string accessor_lines(const indexer::IndexSnapshot& snap,
                           const std::vector<indexer::NameUse>& accessors,
                           std::string_view new_name);

/// Why `count` of them stop a rename, for its summary.
std::string accessor_reason(std::size_t count);

/// The line of `text` around the offset `at`, without its indentation, cut when it is long.
std::string line_at(const std::string& text, std::uint32_t at);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_ACCESSORS_HPP
