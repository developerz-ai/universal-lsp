// C and C++: `int open(int n);` of a header and the code of it. The one body of a workspace is
// joined to its declarations (QueryGraph::entity). Of two, one for each program or platform, none
// is, though the compiler reads a header with the code that includes it: what both have is one
// function there. A declaration renamed without that has no code.
#ifndef ULSP_ENGINE_SRC_INDEX_CODE_HALVES_HPP
#define ULSP_ENGINE_SRC_INDEX_CODE_HALVES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::indexer {

/// The other half of function or variable `node`, where nothing joins them: each body in a file
/// that includes its declaration, by whatever way, or the declarations in what the file of its
/// body includes. Told as what has to be called the same. None of any other language.
std::vector<QueryEdge> code_halves(const IndexSnapshot& snap, std::uint32_t node);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_CODE_HALVES_HPP
