// The RESOLVE section: every source record's last resolution (imports,
// edges with their graph ids, consulted names, import stems), so a warm
// start restores the resolver and the materializer instead of re-resolving
// the workspace. Names are written once, in a section string table.
#ifndef ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP
#define ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP

#include "engine/index/live_index.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cache {

std::string encode_resolutions(std::span<const indexer::PersistedResolution> resolutions);

/// Throws CacheRejected for anything malformed, including a FileId that is
/// not an ordinal of the section's own files.
std::vector<indexer::PersistedResolution> decode_resolutions(std::string_view bytes);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP
