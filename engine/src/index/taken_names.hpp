// What a rename collides with: another thing of the new name, in sight where that is written. One
// of the two hides the other from then on, and no compiler has to say so.
#ifndef ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Where what `name` means now at one of `places` is declared: a variable or a parameter, a
/// definition or an import of that file, each once, by path and offset. The name of symbol `node`
/// stands at `places`; one behind something (`till.load`) is not looked at. Reads the files that
/// have the word, but for those that are not what was indexed.
std::vector<NameUse> taken_names(const IndexSnapshot& snap, std::uint32_t node,
                                 std::span<const SitePlace> places, std::string_view name,
                                 const NameScan& scan);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP
