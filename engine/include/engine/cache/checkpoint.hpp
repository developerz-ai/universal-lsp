// A checkpoint: everything a warm start needs, in one cache directory.
//
//   index.ulix        the ulix container (sections below); written LAST, atomically
//   graph-<seq>.bin   the graph-lite graph (graph_lite_save), named by sequence
//
// Order is what makes a crash harmless: the new graph file is written under a
// new name, then index.ulix is atomically replaced to name it, then older
// graph files are removed. A crash at any step leaves the previous
// index.ulix naming a graph file that still exists. No WAL: the source tree
// is the log — anything lost since the last checkpoint is re-read from disk.
//
// Overlay: given a base (another checkpoint, read-only — a main checkout's
// cache for a worktree, a snapshot for review-at-sha), facts the base already
// holds are not written again: the checkpoint stores only its delta.
#ifndef ULSP_ENGINE_CACHE_CHECKPOINT_HPP
#define ULSP_ENGINE_CACHE_CHECKPOINT_HPP

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/merkle.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/index/live_index.hpp"
#include "engine/workspace/file_table.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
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
    /// Sorted by path, with node ids in the graph being saved.
    std::vector<indexer::RecordPtr> records;
    /// PageRank by node id.
    std::unordered_map<std::uint64_t, float> pagerank;
};

struct Written {
    std::uint64_t sequence = 0;
    /// index.ulix + the graph file.
    std::uint64_t bytes = 0;
};

/// Writes a checkpoint of `state` and `graph` into `dir` (which exists),
/// under an exclusive lock on `dir/lock` (two writers serialize; readers
/// need no lock). The sequence is one past the newest on disk, so a
/// concurrent writer's graph file is never overwritten. `base` (may be
/// empty) answers which facts need not be stored. `fault` is called before
/// each step: graph, write, write-half, fsync, rename, cleanup.
Written write_checkpoint(const std::filesystem::path& dir, CheckpointState state,
                         const graph_lite_graph* graph, const indexer::FactsLookup& base,
                         const FaultHook& fault = {});

struct LoadedCheckpoint {
    CheckpointState state;
    indexer::OwnedGraph graph;
    MerkleTree merkle;
    /// The facts this checkpoint itself stores: what it offers as a base.
    std::unordered_map<analysis::extract::FactsKey, std::shared_ptr<const indexer::Extracted>,
                       analysis::extract::FactsKeyHash>
        extracted;
    /// Records dropped because their facts were in a base that no longer has them.
    std::vector<std::string> missing_facts;
    std::uint64_t bytes = 0;
};

/// One checkpoint, opened in two steps so a warm start pays only for what it
/// uses: the constructor maps and verifies every checksum and decodes the
/// small sections (META, LANGS); `files()` is what a stat reconcile needs;
/// `load()` decodes the rest — facts, records, PageRank, the graph — which a
/// no-op sync never touches. Throws CacheRejected for anything unusable.
class CheckpointReader {
public:
    explicit CheckpointReader(const std::filesystem::path& dir);

    const CheckpointMeta& meta() const noexcept { return meta_; }

    const LanguageVersions& languages() const noexcept { return languages_; }

    std::vector<workspace::StoredFile> files() const;

    LoadedCheckpoint load(const indexer::FactsLookup& base) const;

private:
    std::filesystem::path dir_;
    UlixFile file_;
    CheckpointMeta meta_;
    LanguageVersions languages_;
};

/// `CheckpointReader(dir).load(base)`.
LoadedCheckpoint load_checkpoint(const std::filesystem::path& dir,
                                 const indexer::FactsLookup& base);

/// Reads only META (cheap: for status and for following a base reference).
CheckpointMeta read_meta(const std::filesystem::path& dir);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_CHECKPOINT_HPP
