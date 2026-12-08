// The RESOLVE section: every source record's last resolution (imports,
// edges, consulted names, import stems), so a warm start restores the
// resolver and rebuilds the graph instead of re-resolving the workspace. Names
// are written once, in a section string table. FileIds inside are ordinals
// among the checkpoint's source records (path order, configs skipped).
#ifndef ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP
#define ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP

#include "engine/index/live_index.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cache {

/// Encodes the RESOLVE section one file at a time, so a checkpoint never holds
/// every file's resolution decoded at once.
class ResolutionEncoder {
public:
    ResolutionEncoder();
    ~ResolutionEncoder();
    ResolutionEncoder(const ResolutionEncoder&) = delete;
    ResolutionEncoder& operator=(const ResolutionEncoder&) = delete;
    ResolutionEncoder(ResolutionEncoder&&) = delete;
    ResolutionEncoder& operator=(ResolutionEncoder&&) = delete;

    /// The next source record's resolution (path order).
    void add(const analysis::resolve::FileResolution& resolution);

    /// The section's bytes; the encoder starts over empty.
    std::string finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};

std::string encode_resolutions(std::span<const analysis::resolve::FileResolution> resolutions);

/// Throws CacheRejected for anything malformed, including a FileId that is
/// not an ordinal of the section's own files.
std::vector<analysis::resolve::FileResolution> decode_resolutions(std::string_view bytes);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP
