// The lines where one symbol uses another. An edge says that a function calls `load`; what is
// opened next is the call, in a function of four hundred lines too.
#ifndef ULSP_ENGINE_INDEX_USE_LINES_HPP
#define ULSP_ENGINE_INDEX_USE_LINES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace ulsp::indexer {

/// An edge from `user`, a definition or a file's top level, to `used`.
struct UseEdge {
    std::uint32_t user = 0;
    std::uint32_t used = 0;
    EdgeProof proof = EdgeProof::proven;
};

/// The 1-based lines of `user`'s file where each of them uses the other, ascending, each once.
/// None where no name in the code says it: a route, an override, an implied constructor. Of a
/// proven edge the lines that it is proven by, and which others write the name and may mean the
/// symbol (UseLines::open). A file is read only where there is such another, or where the user of
/// a guess writes the name in more than one way (`load`, `json.load`): what cannot be the symbol
/// is left out then. For the edges an answer lists, not for all of a hub.
/// `together`: the definitions that the question names beside those that the edges lead to. A line
/// that can mean such a one and them, and nothing else, proves its edge.
std::vector<UseLines> use_lines(const IndexSnapshot& snap, std::span<const UseEdge> edges,
                                const NameScan& scan, SymbolNodes together = {});

/// Fills in Related::use of the first `limit` of `rel`, each way. `group`: relations()'s.
void tell_lines(const IndexSnapshot& snap, Relations& rel, std::size_t limit, const NameScan& scan,
                SymbolNodes group = {});

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_USE_LINES_HPP
