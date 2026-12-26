// The in-repo index marker (ADR 0014): `<root>/.ulsp/index.json`. A ONE-WAY
// DOOR — dz `stat`s this path and reads these fields to decide "usable
// index?" without starting an engine. Fields are additive; readers ignore
// unknown ones. Written atomically, only by `ulsp init` / `ulsp sync`, only
// after a complete, consistent checkpoint. `.ulsp/` carries its own
// `.gitignore` (`*`) so it is never committed.
#ifndef ULSP_ENGINE_CACHE_MARKER_HPP
#define ULSP_ENGINE_CACHE_MARKER_HPP

#include "engine/core/error.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace ulsp::cache {

inline constexpr std::uint32_t marker_format = 1;

struct Marker {
    std::uint32_t format = marker_format;
    std::string engine_version;
    std::string cache_dir;
    std::uint64_t epoch = 0;
    bool complete = false;

    friend bool operator==(const Marker&, const Marker&) = default;
};

std::filesystem::path marker_path(const std::filesystem::path& root);

/// The checkout takes no marker from this user: it is read-only, or there is no directory on its
/// filesystem that is safe to prepare one in (a container, a checkout a group may write to). The
/// index needs none.
class MarkerRefused final : public core::IoError {
public:
    using core::IoError::IoError;
};

/// Writes `.ulsp/.gitignore` and then `.ulsp/index.json`, each atomically. Throws MarkerRefused,
/// or IoError for any other failure.
void write_marker(const std::filesystem::path& root, const Marker& marker);

struct MarkerRead {
    std::optional<Marker> marker;
    /// Why there is none: absent, unreadable, not JSON, a field missing.
    std::string problem;
};

MarkerRead read_marker(const std::filesystem::path& root);

/// ", written by ulsp 0.7.0 for the cache <dir>" when `marker` speaks of another
/// cache than `cache_dir`; else "". Each version keeps its own cache and the last
/// `init` or `sync` writes the marker: "complete" is then about that one.
std::string other_writer(const Marker& marker, const std::filesystem::path& cache_dir);

/// What makes an index usable (ADR 0014): present, readable, `complete`. Usable to
/// the version that wrote it: another one has a cache of its own, or none yet.
inline bool usable(const MarkerRead& read) {
    return read.marker && read.marker->complete;
}

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_MARKER_HPP
