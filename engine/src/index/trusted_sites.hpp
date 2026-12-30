// The uses that an answer is certain of and a write is not. In Python `self.gate = Gate()` says
// what a Box has, and `box.gate = other` of a parameter `box` says nothing
// (docs/analysis/README.md, "What an object is given"): `self.gate.shut()` has a certain edge. It
// is another's `shut` all the same where that `box` is a Box, and a rename that leaves it, or takes
// it along, is silent damage.
#ifndef ULSP_ENGINE_SRC_INDEX_TRUSTED_SITES_HPP
#define ULSP_ENGINE_SRC_INDEX_TRUSTED_SITES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/reference_sites.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::indexer {

/// Whether the edge of reference `ref` of source file `file` is one of those.
bool on_trust(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t ref);

/// Each of them that writes the name of the member `node`, whichever it is taken to mean, by file
/// and offset; none is certain. None of what is no member: an object is what was written.
std::vector<ReferenceSite> trusted_sites(const IndexSnapshot& snap, std::uint32_t node);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TRUSTED_SITES_HPP
