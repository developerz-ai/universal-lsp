// `ulsp index snapshot <dir>`: a consistent copy of a cache directory while a
// writer may be checkpointing into it (replaces dz's `VACUUM INTO`).
//
// Checkpoint files are immutable once named (a checkpoint writes new names
// and renames), so a hardlink pins exactly one version: link index.ulix,
// read which facts segments and packs it names, link those. A checkpoint that
// raced in between may have removed one — then the attempt starts over.
// Across filesystems, where links fail, the files are copied instead. The
// result is verified by loading it, in a directory of its own in the new one, and
// only then gets its names there, the index last. Nothing that has one of them
// is replaced, and none is taken away again. Killed on the way, it leaves that
// directory and maybe some parts with no index: the next one takes both away,
// where a lock tells it that nobody is at work there any more.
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

/// `to` must not exist, or hold nothing but what an export that was killed left; on a filesystem
/// without locks, nothing at all. Throws FileExists when it does or somebody else writes to it,
/// CacheRejected when `from` holds no usable checkpoint or `base` has not the facts it needs.
SnapshotExport export_snapshot(const std::filesystem::path& from, const std::filesystem::path& to,
                               const indexer::FactsLookup& base);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_SNAPSHOT_EXPORT_HPP
