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
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Whether the edge of reference `ref` of source file `file` is one of those.
bool on_trust(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t ref);

/// Whether the `name` at `begin` of `text`, what file `file` holds by now, is one of them. Of a
/// text that is not the one indexed nobody knows where they stand: any `name` in it may be one.
bool trusted_at(const IndexSnapshot& snap, std::uint32_t file, std::string_view text,
                std::string_view name, std::uint32_t begin);

/// Each of them that writes the name of the member `node`, whichever it is taken to mean, by file
/// and offset; none is certain. None of what is no member: an object is what was written.
std::vector<ReferenceSite> trusted_sites(const IndexSnapshot& snap, std::uint32_t node);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TRUSTED_SITES_HPP
