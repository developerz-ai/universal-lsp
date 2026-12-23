// Who uses a definition. The graph's in-edges say it but for one case: `new Till(3)`
// names the class, and runs its constructor. Every answer to "what depends on this"
// (impact, affected, relations, explore, unreferenced, a trace, the LSP's call hierarchy)
// reads the edges here, so that none of them says zero where another says fifteen.
//
// Which edges are calls is analysis::graph::is_call: a construction is one. Which methods
// are constructors is their language's plugin's to say (`receivers.constructors`).
#ifndef ULSP_ENGINE_INDEX_CALLERS_HPP
#define ULSP_ENGINE_INDEX_CALLERS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/reference_sites.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::indexer {

/// The type callable `row` is a member of, wherever it stands: the one its declaration is
/// in (`int Gate::run() {}`), else the one its qualified name names, in its own file
/// first (`Gate::~Gate() {}`, whose declaration is no symbol). kNoRow: none, or no telling.
analysis::index::Row member_of(const IndexSnapshot& snap, analysis::index::Row row);

/// The symbol whose name `row` has: the type, for a destructor and for a constructor
/// called what its type is; `row` itself for any other. Neither is renamed alone.
analysis::index::Row name_owner(const IndexSnapshot& snap, analysis::index::Row row);

/// The types whose construction runs `node`: the one it is a constructor of, first, and
/// each that inherits it, a proven subclass with no constructor of its own. Empty: `node`
/// is no constructor.
std::vector<std::uint32_t> types_made_by(const IndexSnapshot& snap, std::uint32_t node);

/// The edges to `node` (QueryGraph::entity_in), and for a constructor those that make an
/// instance of the types above, whichever of its overloads each of them runs. One edge a
/// user and kind, the surest.
std::vector<QueryEdge> uses_of(const IndexSnapshot& snap, std::uint32_t node);

/// Where code makes an instance of the types above: the uses of a constructor that do not
/// spell its name. Sorted by file then offset. What reference_sites leaves out, as a
/// rename of the constructor must.
std::vector<ReferenceSite> construction_sites(const IndexSnapshot& snap, std::uint32_t node);

/// Where code uses `node` by the name an import gives it: `start()` after `from till import
/// open_till as start`, through a file that hands it on too. Sorted by file then offset;
/// left out by reference_sites for the same reason.
std::vector<ReferenceSite> alias_sites(const IndexSnapshot& snap, std::uint32_t node);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_CALLERS_HPP
