// A checkpoint: everything a warm start needs, in one cache directory.
//
//   index.ulix        the ulix container: file table, records, the facts
//                     segment list, the pack index; written LAST, atomically
//   pack-<seq>.ulp    the large sections — the read model (VIEW), resolutions,
//                     search — as content-addressed chunks (engine/cache/pack_store)
//   facts-<seq>.ulf   facts segments, append-only (engine/cache/facts_store)
//   graph-<seq>.bin   the graph-lite graph (graph_lite_save), named by sequence
//
// Incremental: a checkpoint writes only facts no segment holds yet, only
// chunks no pack holds yet (an edit rewrites the read-model columns' touched
// segments, not the columns), and a new graph file only when the graph changed
// since the one it follows; index.ulix itself is rewritten, and is small.
//
// Order is what makes a crash harmless: new segments and graph files are
// written under new names, then index.ulix is atomically replaced to name
// them, then files no index names are removed. A crash at any step leaves the
// previous index.ulix naming files that still exist. No WAL: the source tree
// is the log — anything lost since the last checkpoint is re-read from disk.
//
// Overlay: given a base (another checkpoint, read-only — a main checkout's
// cache for a worktree, a snapshot for review-at-sha), facts the base already
// holds are not written again: the checkpoint stores only its delta.
#ifndef ULSP_ENGINE_CACHE_CHECKPOINT_HPP
#define ULSP_ENGINE_CACHE_CHECKPOINT_HPP

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/facts_store.hpp"
#include "engine/cache/merkle.hpp"
#include "engine/cache/pack_store.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/index/live_index.hpp"
#include "engine/workspace/file_table.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::cache {

struct CheckpointMeta {
    std::string engine_version;
    /// The workspace root (realpath) it was taken of.
    std::string root;
    std::uint64_t epoch = 0;
    std::uint64_t sequence = 0;
    std::string graph_file;
    /// Every file of the workspace was integrated (nothing pending).
    bool complete = false;
    /// The overlay base's cache directory, "" for none.
    std::string base_dir;
};

/// Language id -> extractor version (grammar + rules + plugin + engine), as
/// of the checkpoint: what `invalidate` compares against the running binary.
using LanguageVersions = std::vector<std::pair<std::string, std::uint64_t>>;

struct CheckpointState {
    CheckpointMeta meta;
    LanguageVersions languages;
    std::vector<workspace::StoredFile> files;
    /// Loading: the records whose facts were found, path order.
    std::vector<indexer::RecordPtr> records;
    /// Saving: the read model (records with node ids in the graph saved).
    /// Loading: the VIEW, zero-copy; null when records had to be dropped.
    std::shared_ptr<const indexer::ReadModel> model;
    /// Saving: the RESOLVE section (cache::ResolutionEncoder); "" for none.
    std::string resolutions;
    /// Saving: RESOLVE is unchanged since the checkpoint `packs` describes —
    /// carried over, never decoded or encoded again.
    bool keep_resolutions = false;
    /// The facts segments the checkpoint names.
    std::vector<FactsSegment> segments;
    /// Saving: the model's search index (SymbolSearch::save), "" for none.
    std::string search;
    /// Saving: SEARCH is unchanged since the checkpoint `packs` describes.
    bool keep_search = false;
    /// Saving: the previous checkpoint's packs, whose chunks are reused.
    /// Loading: the packs this checkpoint names.
    PackIndex packs;
};

struct Written {
    std::uint64_t sequence = 0;
    /// Everything written this time: new facts, a new graph file, index.ulix.
    std::uint64_t bytes = 0;
    std::uint64_t facts_bytes = 0;
    std::uint64_t graph_bytes = 0;
    std::uint64_t index_bytes = 0;
    /// The new pack (0 when every chunk was already stored).
    std::uint64_t pack_bytes = 0;
    /// The graph file of the previous checkpoint was kept (no graph change).
    bool graph_reused = false;
    std::vector<FactsSegment> segments;
    std::string graph_file;
    PackIndex packs;
};

/// Writes a checkpoint of `state` into `dir` (which exists), under an
/// exclusive lock on `dir/lock` (two writers serialize; readers need no
/// lock). The sequence is one past the newest on disk, so a concurrent
/// writer's files are never overwritten. `graph`: the graph to save; null
/// keeps `state.meta.graph_file` (which must still exist: IoError otherwise).
/// `base` (may be empty) answers which facts need not be stored. `fault` is
/// called before each step: facts, graph, pack, write, write-half, fsync,
/// rename, cleanup.
Written write_checkpoint(const std::filesystem::path& dir, CheckpointState state,
                         const graph_lite_graph* graph, const indexer::FactsLookup& base,
                         const FaultHook& fault = {});

struct LoadedCheckpoint {
    CheckpointState state;
    /// Loads the graph on demand (CacheRejected when it is unusable).
    indexer::GraphLoader graph;
    MerkleTree merkle;
    /// The facts this checkpoint itself stores: what it offers as a base.
    FactsMap extracted;
    /// Records dropped because their facts were in a base that no longer has them.
    std::vector<std::string> missing_facts;
    /// Decodes the RESOLVE section on demand. Null when records were dropped.
    indexer::ResolutionLoader resolutions;
    /// index.ulix and the facts segments read.
    std::uint64_t bytes = 0;
};

/// One checkpoint, opened in two steps so a warm start pays only for what it
/// uses: the constructor maps and verifies every checksum and decodes the
/// small sections (META, LANGS); `files()` is what a stat reconcile needs;
/// `load()` decodes facts and records and maps the read model — which a
/// no-op sync never touches. The graph and the resolutions load only when
/// asked (going live). Throws CacheRejected for anything unusable.
class CheckpointReader {
public:
    explicit CheckpointReader(const std::filesystem::path& dir);

    const CheckpointMeta& meta() const noexcept { return meta_; }

    const LanguageVersions& languages() const noexcept { return languages_; }

    std::vector<workspace::StoredFile> files() const;

    /// The facts segments index.ulix names.
    std::vector<FactsSegment> segments() const;

    LoadedCheckpoint load(const indexer::FactsLookup& base) const;

private:
    std::filesystem::path dir_;
    std::shared_ptr<const CheckpointFile> file_;
    CheckpointMeta meta_;
    LanguageVersions languages_;
};

/// Whether a checkpoint with these packs stores RESOLVE / SEARCH, so the next
/// one can keep them (`CheckpointState::keep_resolutions`, `keep_search`).
bool stores_resolutions(const PackIndex& packs) noexcept;
bool stores_search(const PackIndex& packs) noexcept;

/// `CheckpointReader(dir).load(base)`.
LoadedCheckpoint load_checkpoint(const std::filesystem::path& dir,
                                 const indexer::FactsLookup& base);

/// Reads only META (cheap: for status and for following a base reference).
CheckpointMeta read_meta(const std::filesystem::path& dir);

/// The files besides index.ulix that `dir`'s checkpoint names — graph, facts
/// segments, packs — read from index.ulix alone (none of them need exist).
std::vector<std::string> checkpoint_parts(const std::filesystem::path& dir);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_CHECKPOINT_HPP
