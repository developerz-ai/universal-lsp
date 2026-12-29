// The last word on what a rename writes. A place comes to it by an edge, by the text, by a family
// or an import, and each of these can be wrong. What the index proves of one reference is not: it
// means the definitions it means, and is renamed with one of them or not at all.
#ifndef ULSP_ENGINE_SRC_INDEX_PROVEN_ELSEWHERE_HPP
#define ULSP_ENGINE_SRC_INDEX_PROVEN_ELSEWHERE_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Which of `places`, all that a rename of `name` writes, its definitions too, are proven to mean
/// a definition that is none of them: by their index, ascending. Nothing is said of a place in one
/// of the files `changed`, which are not what was indexed, nor by a definition there.
std::vector<std::size_t> proven_elsewhere(const IndexSnapshot& snap, std::string_view name,
                                          std::span<const SitePlace> places,
                                          const std::set<std::uint32_t>& changed = {});

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_PROVEN_ELSEWHERE_HPP
