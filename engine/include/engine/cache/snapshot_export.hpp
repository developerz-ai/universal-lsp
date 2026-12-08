// `ulsp index snapshot <dir>`: a consistent copy of a cache directory while a
// writer may be checkpointing into it (replaces dz's `VACUUM INTO`).
//
// Checkpoint files are immutable once named (a checkpoint writes new names
// and renames), so a hardlink pins exactly one version: link index.ulix,
// read which facts segments and packs it names, link those. A checkpoint that
// raced in between may have removed one — then the attempt starts over.
// Across filesystems, where links fail, the files are copied instead. The
// result is verified by loading it before success is reported.
#ifndef ULSP_ENGINE_CACHE_SNAPSHOT_EXPORT_HPP
#define ULSP_ENGINE_CACHE_SNAPSHOT_EXPORT_HPP

#include "engine/cache/checkpoint.hpp"

#include <filesystem>

namespace ulsp::cache {

struct SnapshotExport {
    CheckpointMeta meta;
    bool linked = false; // hardlinks (same filesystem), else copies
    unsigned attempts = 0;
};

/// `to` must not exist or be an empty directory. Throws ConfigError for a
/// non-empty `to`, CacheRejected when `from` holds no usable checkpoint.
SnapshotExport export_snapshot(const std::filesystem::path& from, const std::filesystem::path& to,
                               const indexer::FactsLookup& base);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_SNAPSHOT_EXPORT_HPP
