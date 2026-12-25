// Writes the RESOLVE section: every source record's last resolution (imports,
// edges, consulted names, import stems), so a warm start goes on from them
// instead of re-resolving the workspace. Names are written once, in a section
// string table. FileIds inside are ordinals among the checkpoint's source
// records (path order, configs skipped). StoredResolutions reads it.
#ifndef ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP
#define ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP

#include "analysis/resolve/types.hpp"
#include "engine/cache/stored_resolutions.hpp"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ulsp::cache {

/// Encodes the RESOLVE section one file at a time, so a checkpoint never holds
/// every file's resolution decoded at once.
class ResolutionEncoder {
public:
    using FileId = analysis::resolve::FileId;

    ResolutionEncoder();
    /// After `stored`, whose files can be kept: `moved` has, for each file there, its ordinal in
    /// the section this writes, or kNoFile. In the same order as there.
    ResolutionEncoder(std::shared_ptr<const StoredResolutions> stored, std::vector<FileId> moved);
    ~ResolutionEncoder();
    ResolutionEncoder(const ResolutionEncoder&) = delete;
    ResolutionEncoder& operator=(const ResolutionEncoder&) = delete;
    ResolutionEncoder(ResolutionEncoder&&) = delete;
    ResolutionEncoder& operator=(ResolutionEncoder&&) = delete;

    /// The next source record's resolution (path order).
    void add(const analysis::resolve::FileResolution& resolution);
    /// The next source record's is what `stored` has of its file `file`, which is neither
    /// decoded nor encoded.
    void keep(FileId file);

    /// The section's bytes. Nothing is added after it.
    std::string finish();

private:
    class State;
    std::unique_ptr<State> state_;
};

std::string encode_resolutions(std::span<const analysis::resolve::FileResolution> resolutions);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_RESOLVE_CODEC_HPP
