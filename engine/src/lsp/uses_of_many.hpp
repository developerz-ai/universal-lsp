// What is read once for the uses of several symbols: a code lens tells them of each that a file
// defines, and most files that use one of those use more.
#ifndef ULSP_ENGINE_SRC_LSP_USES_OF_MANY_HPP
#define ULSP_ENGINE_SRC_LSP_USES_OF_MANY_HPP

#include "index/file_refs.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <map>
#include <stop_token>
#include <vector>

namespace ulsp::lsp::detail {

struct UsesOfMany {
    /// Of `symbols`, those that `snap` has: the folder's index, which outlives this.
    UsesOfMany(Service& service, const indexer::SnapshotPtr& snap,
               const std::vector<Symbol>& symbols, const std::stop_token& stop);

    indexer::FileRefs refs;
    /// What the index has of each and its text does not say to be another's (settled_sites), by
    /// node.
    std::map<std::uint32_t, std::vector<indexer::ReferenceSite>> settled;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_USES_OF_MANY_HPP
