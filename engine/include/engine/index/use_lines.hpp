// The lines where one symbol uses another. An edge says that a function calls `load`; what is
// opened next is the call, in a function of four hundred lines too.
#ifndef ULSP_ENGINE_INDEX_USE_LINES_HPP
#define ULSP_ENGINE_INDEX_USE_LINES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace ulsp::indexer {

/// An edge from `user`, a definition or a file's top level, to `used`.
struct UseEdge {
    std::uint32_t user = 0;
    std::uint32_t used = 0;
};

/// The 1-based lines of `user`'s file where each of them uses the other, ascending, each once.
/// None where no name in the code says it: a route, an override, an implied constructor. A file is
/// read only where its user writes the name in more than one way (`load`, `json.load`): what
/// cannot be the symbol is left out then. For the edges an answer lists, not for all of a hub.
std::vector<std::vector<std::uint32_t>>
use_lines(const IndexSnapshot& snap, std::span<const UseEdge> edges, const NameScan& scan);

/// Fills in Related::lines of the first `limit` of `rel`, each way.
void tell_lines(const IndexSnapshot& snap, Relations& rel, std::size_t limit, const NameScan& scan);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_USE_LINES_HPP
