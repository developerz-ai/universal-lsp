// One workspace's index, end to end — the integration core every front-end
// (CLI verbs, MCP, LSP, the daemon) drives:
//
//   Workspace (walk, watch, FileTable, epochs)
//     └─ changed files ─▶ extract jobs on the BackgroundPool (parse + FileFacts,
//                         reusing cached facts by content hash)
//          └─ committer Strand: LiveIndex.apply (resolve, materialize into
//             graph-lite via GraphSink, PageRank) ─▶ publish IndexSnapshot
//
// Warm start: the constructor loads the newest checkpoint from the engine
// cache (engine/cache) and publishes it at once — answers flow before any
// walk. `reconcile` then walks the disk against the checkpoint's file table
// (stat fast path) and the published status carries the pending files until
// `settle` integrates them.
//
// The cache is never trusted past its first lie. Facts decode at first use, so an
// entry that passed its checksums can still turn out undecodable inside a commit,
// or in a query on another thread. From then on nothing read from that cache is
// used: it is dropped, on disk too, and the workspace is indexed from source
// (`catch_up`, and every integration, see to it). The rebuild reads no cache, so
// it cannot meet the failure again.
//
// Driven by ONE owner thread (a CLI verb, the daemon loop, a test), which
// must not be a worker of the pool. Readers on any thread call `snapshot()`.
#ifndef ULSP_ENGINE_INDEX_WORKSPACE_INDEX_HPP
#define ULSP_ENGINE_INDEX_WORKSPACE_INDEX_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/overlay.hpp"
#include "engine/cache/usage.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"
#include "engine/core/snapshot.hpp"
#include "engine/core/strand.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/index/live_index.hpp"
#include "engine/workspace/workspace.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <source_location>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::indexer {

struct IndexOptions {
    /// The workspace's languages; every snapshot keeps them alive.
    std::shared_ptr<const analysis::parse::LanguageRegistry> registry;
    core::BackgroundPool* pool = nullptr;
    const core::Clock* clock = nullptr;
    /// Null: nothing is logged.
    core::Logger* log = nullptr;
    /// Null: a NullWatcher (batch verbs learn the disk from their walk alone).
    std::function<std::unique_ptr<watch::Watcher>(const std::filesystem::path&)> watcher;
    workspace::GitEnv git_env;
    /// The cache directory; nullopt keeps everything in memory.
    std::optional<std::filesystem::path> cache_dir;
    /// An explicit overlay base (a snapshot, another checkout's cache).
    std::optional<std::filesystem::path> base_dir;
    /// Look for a linked worktree's main checkout cache as the base.
    bool auto_base = true;
    cache::CacheEnv cache_env;
    /// False: ignore any checkpoint and build from source (`index --rebuild`).
    bool load_cache = true;
    /// False: load the cache but never write it — a reader of a cache another
    /// process writes (ADR 0015: one writer per cache directory).
    bool write_cache = true;
    /// The first epoch is at least this: above every number an earlier index of
    /// this process published for a state the cache does not hold.
    std::uint64_t min_epoch = 0;
    /// The owner is closing: from then on reconciling and integrating throw
    /// `Cancelled`, leaving what they did not finish pending. A graph apply
    /// already begun and `checkpoint()` run to the end.
    std::stop_token stop;
    cache::FaultHook checkpoint_fault;
    /// Test seam: makes chosen files' extraction fail (see run_extract_jobs).
    ExtractFault extract_fault;
};

struct LoadReport {
    enum class Source : std::uint8_t { none, own, base };

    Source source = Source::none;
    /// Why a checkpoint was not used ("" when one was, or none existed).
    std::string discarded;
    /// Languages whose extractor version changed since the checkpoint.
    std::vector<std::string> invalidated_languages;
    /// The checkpoint knew other languages: files they may claim differently were
    /// queued to be detected again.
    bool languages_moved = false;
    /// Files queued for re-extraction: stale language, facts lost from a base.
    std::size_t stale_files = 0;
    std::uint64_t bytes = 0;
    /// Opening the checkpoint: verify checksums, decode META, LANGS, FILES.
    std::chrono::nanoseconds elapsed{0};
    /// `load_answers`: decoding facts and records, mapping the read model ...
    std::chrono::nanoseconds decode{0};
    /// ... and building the first snapshot from them.
    std::chrono::nanoseconds publish{0};
};

struct SettleReport {
    SnapshotPtr snapshot;
    /// Files integrated: added, modified, removed, re-extracted.
    std::size_t changed = 0;
    std::uint64_t parsed = 0;
    std::uint64_t reused = 0;
    /// Files whose extraction failed: indexed as file nodes with a reason.
    std::uint64_t failed = 0;
    ApplyStats apply;
};

class WorkspaceIndex {
public:
    /// Checkpoints at most this often while dirty (`maybe_checkpoint`).
    static constexpr std::chrono::minutes checkpoint_interval{5};
    /// A checkpoint writes a compacted read model past this share of tombstones.
    static constexpr double compact_on_save = 0.05;

    /// Loads (or not) and publishes. Throws ConfigError / IoError for an
    /// unusable root or cache directory; a bad checkpoint is not an error —
    /// it is discarded, the reason logged and kept in `load_report()`.
    WorkspaceIndex(const std::filesystem::path& root, IndexOptions options);
    /// Checkpoints when dirty (shutdown); a failure is logged, never thrown.
    ~WorkspaceIndex();
    WorkspaceIndex(const WorkspaceIndex&) = delete;
    WorkspaceIndex& operator=(const WorkspaceIndex&) = delete;
    WorkspaceIndex(WorkspaceIndex&&) = delete;
    WorkspaceIndex& operator=(WorkspaceIndex&&) = delete;

    /// The published snapshot. After a warm start it is empty until
    /// `load_answers` (or the first integration) decoded the checkpoint.
    SnapshotPtr snapshot() const { return published_.acquire(); }

    /// Decodes the checkpoint's records and facts, maps its read model and publishes them:
    /// what a warm start answers from. Idempotent; a no-op without a checkpoint.
    void load_answers();

    /// Starts decoding the checkpoint's body on the pool, so a caller that
    /// will want answers overlaps it with `reconcile`'s walk. `load_answers`
    /// then waits for it instead of decoding.
    void prefetch_answers();

    /// Restores the committer (graph, resolver) in the background, so the
    /// first integration after a warm start is incremental at once. Returns
    /// immediately (the future is ready when it finished; later work on the
    /// committer runs after it anyway). For a long-lived index (daemon, MCP);
    /// a one-shot verb never needs it.
    std::future<void> prepare_live();

    /// Walks the disk against the loaded state once; publishes the pending files.
    void reconcile();

    /// Reconciles, then integrates everything pending and publishes.
    SettleReport settle();

    /// Pumps watcher events; integrates when the workspace epoch moved.
    void pump(std::chrono::milliseconds max_wait);

    /// Demand-driven indexing (ADR 0015): integrates the pending files among
    /// `wanted` now; every other pending file stays pending.
    SettleReport integrate_first(const std::set<std::string, std::less<>>& wanted);

    /// What a request does first: takes in every change made to the disk before
    /// it, debounced or not, and drops a cache some reader could not decode.
    /// Publishes the new pending set; integrates nothing.
    void catch_up();

    /// Moves watcher events into the workspace without integrating them;
    /// publishes the new pending set when the disk moved. Drops an undecodable
    /// cache, as `catch_up` does.
    void pump_events(std::chrono::milliseconds max_wait);

    /// A client opened / closed `path`: in-flight background work on it is superseded.
    void set_interactive(const std::string& path, bool interactive);

    bool dirty() const noexcept { return dirty_; }

    /// Writes a checkpoint when dirty and a cache directory is set; the
    /// bytes written, nullopt when nothing was written.
    std::optional<std::uint64_t> checkpoint();

    /// The checkpoint cadence of a long-lived process (docs/engine/cache.md):
    /// `checkpoint()` when dirty and either the index is complete while the
    /// cache on disk is not (readers and reloads start from here), or
    /// `checkpoint_interval` passed since the last checkpoint written or
    /// loaded. Never per edit: a checkpoint rebuilds the search and encodes a
    /// pack, and an agent's edit storm would pay that for every write.
    std::optional<std::uint64_t> maybe_checkpoint();

    const LoadReport& load_report() const noexcept { return load_; }

    /// Times a cache already opened was discarded: everything it answered is
    /// pending again.
    std::uint64_t discards() const noexcept { return discards_; }

    /// Built from source: the cache was refused at load or discarded later. A
    /// writer's checkpoints were no use to this index, and may never be.
    bool built_from_source() const noexcept { return discards_ > 0 || !load_.discarded.empty(); }

    /// Whether the cache directory holds a checkpoint of this root that this
    /// binary opens. False for another version's format: an older daemon's,
    /// still serving its sessions after an upgrade.
    bool cache_readable() const;

    /// This process took the writer lock and keeps its own index rather than
    /// reopening a cache it cannot read: it writes from now on, and its next
    /// checkpoint replaces the unreadable one with all of its state.
    void start_writing();

    /// What the last `checkpoint()` wrote (zeros before the first).
    const cache::Written& last_written() const noexcept { return last_written_; }

    const ExtractCounters& counters() const noexcept { return counters_; }

    const std::filesystem::path& root() const noexcept { return root_; }

    /// Null before `reconcile`.
    const workspace::Workspace* workspace() const noexcept { return ws_.get(); }

    std::uint64_t epoch() const noexcept { return epoch_; }

    std::uint64_t checkpoint_sequence() const noexcept { return sequence_; }

    /// The files `snapshot()->status().pending` counts. The owner's thread only.
    const std::set<std::string, std::less<>>& pending() const noexcept { return pending_; }

    /// Nothing pending: every change on disk is integrated.
    bool complete() const noexcept;

    /// The overlay base in use, if any.
    const cache::OverlayBase* base() const noexcept { return base_.get(); }

private:
    void load();
    /// Takes the cheap part of a checkpoint (meta, file table) now; keeps
    /// the reader for `load_answers`.
    void open_head(std::unique_ptr<cache::CheckpointReader> reader, LoadReport::Source source);
    void adopt(cache::LoadedCheckpoint loaded);
    /// Queues what a partial checkpoint had not integrated.
    void queue_unfinished(const ReadModel& model);
    void queue_redetected(const ReadModel& model);
    void log(core::LogLevel level, const std::string& message,
             std::source_location at = std::source_location::current()) const;
    /// Publishes the current status; rebuilds the snapshot body only when
    /// `rebuilt` (files were integrated), else shares the published one.
    void publish(bool rebuilt);
    /// Adds what the workspace saw change since the last call to the pending files.
    void absorb();
    FactsLookup lookup() const;
    /// `only`: integrate just these of the pending files; the rest stay pending.
    /// All or nothing: what it throws leaves every file it took pending.
    SettleReport integrate(const std::set<std::string, std::less<>>* only = nullptr);
    SettleReport integrate_pending(const std::set<std::string, std::less<>>* only);
    /// Takes the files to integrate (`only`, as above) out of the pending ones.
    std::set<std::string, std::less<>> take_pending(const std::set<std::string, std::less<>>* only);
    SettleReport integrate_files(const std::set<std::string, std::less<>>& paths);
    /// Nothing the opened cache said is used from here on: back to an empty index
    /// with every file pending. The overlay base goes too unless `keep_base`.
    void discard_cache(const std::string& why, bool keep_base = false);
    /// `discard_cache`, once a reader reported an entry that does not decode.
    void discard_rejected();

    /// Runs `fn` on the committer strand and waits for it.
    template <class F>
    void on_committer(F&& fn);

    std::filesystem::path root_;
    IndexOptions options_;
    std::unique_ptr<cache::OverlayBase> base_;
    /// The cache directory's last-use stamp (docs/engine/cache.md, "Hygiene").
    std::optional<cache::UsageStamp> usage_;
    /// A checkpoint whose body is not decoded yet (see `load_answers`).
    std::unique_ptr<cache::CheckpointReader> body_;
    std::future<cache::LoadedCheckpoint> prefetch_;
    /// The body must be decoded even when nothing changed on disk: stale
    /// language versions, an incomplete or base-started checkpoint.
    bool needs_body_ = false;
    /// The checkpoint was taken with other languages, or other versions of them,
    /// than this index has: `queue_redetected` runs on adopt.
    bool languages_moved_ = false;
    workspace::FileTable seed_;
    std::unique_ptr<workspace::Workspace> ws_;
    LiveIndex live_;
    std::uint64_t epoch_ = 0;
    std::uint64_t sequence_ = 0;
    /// The workspace epoch up to which its changes are in `pending_`.
    workspace::Epoch absorbed_{0};
    /// Files to integrate, sorted. The one such set: a chunk takes its own paths out
    /// and leaves the rest where it is.
    std::set<std::string, std::less<>> pending_;
    /// The checkpoint on disk this index was opened from or wrote last.
    std::optional<core::Hash128> own_checkpoint_;
    bool dirty_ = false;
    /// Facts of a checkpoint whose view could not be used, for reuse by content.
    cache::FactsMap reuse_;
    /// The own checkpoint's facts segments and packs, which the next
    /// checkpoint extends or keeps.
    std::vector<cache::FactsSegment> segments_;
    cache::PackIndex packs_;
    cache::Written last_written_;
    /// When the cache on disk last matched this index: written, or loaded warm.
    std::optional<std::chrono::steady_clock::time_point> last_checkpoint_;
    /// The cache on disk is a complete, current checkpoint of this workspace.
    bool cache_complete_ = false;
    LoadReport load_;
    /// Shared with every lazy entry of the cache in use, and of its base.
    std::shared_ptr<DecodeHealth> health_ = std::make_shared<DecodeHealth>();
    std::uint64_t discards_ = 0;
    ExtractCounters counters_;
    /// The trees of the files edited last: their next save reparses incrementally.
    RecentTrees recent_trees_;
    core::Published<IndexSnapshot> published_;
    core::Strand committer_; // last: drained before the state it mutates dies
};

template <class F>
inline void WorkspaceIndex::on_committer(F&& fn) {
    std::promise<void> done;
    auto finished = done.get_future();
    committer_.post([&fn, &done] {
        try {
            fn();
            done.set_value();
        } catch (...) {
            done.set_exception(std::current_exception());
        }
    });
    finished.get();
}

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_WORKSPACE_INDEX_HPP
