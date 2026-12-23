// The search section of the checkpoint a process has just written, as it lies on
// disk: the process goes on from it as a warm start would, on clean mapped pages
// and not on a copy in its heap (docs/engine/cache.md).
#ifndef ULSP_ENGINE_CACHE_MAPPED_SEARCH_HPP
#define ULSP_ENGINE_CACHE_MAPPED_SEARCH_HPP

#include "engine/core/hash.hpp"

#include <filesystem>
#include <memory>
#include <string_view>

namespace ulsp::cache {

struct MappedSearch {
    /// SymbolSearch::save as a cold block; empty: none.
    std::string_view bytes;
    /// Keeps the mapping.
    std::shared_ptr<const void> keep;
};

/// SEARCH of `dir`'s checkpoint, if it still is the one with this fingerprint.
/// Nothing when it is not, stores none or cannot be read: whoever needs a search
/// builds one.
MappedSearch map_search(const std::filesystem::path& dir, const core::Hash128& fingerprint);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_MAPPED_SEARCH_HPP
