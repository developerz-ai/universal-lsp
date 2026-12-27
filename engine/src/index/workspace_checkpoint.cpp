// WorkspaceIndex's checkpoint: taking a loaded one over (`adopt`), what it
// hands engine/cache to persist, and which parts it keeps from the previous
// checkpoint (facts segments, packed sections that cannot have changed). The owner
// begins one and takes in what it wrote; in between it runs on the committer and a
// pool, so no request waits for it. See docs/engine/cache.md.
#include "analysis/search/symbol_search.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/mapped_search.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/core/error.hpp"
#include "engine/core/heap.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/version.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <future>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace ulsp::indexer {

/// The checkpoint was taken part way: its file table lists every file seen, its
/// records only those integrated. The walk finds the rest unchanged on disk, so
/// nothing else would ever queue them.
void WorkspaceIndex::queue_unfinished(const ReadModel& model) {
    const auto files = ws_ ? ws_->files().stored() : seed_.stored();
    std::set<std::string, std::less<>> gone;
    for (const auto& record : model.records()) {
        gone.insert(record->path);
    }
    for (const auto& file : files) {
        gone.erase(file.path);
        const auto at = model.file_index(file.path);
        if (!at || model.records()[*at]->content != file.hash) {
            pending_.insert(file.path);
        }
    }
    pending_.merge(gone); // deleted before the checkpoint, its record not dropped yet
}

/// The checkpoint's languages are not this index's (a plugin installed, updated or
/// removed; an engine upgrade): a file may be another language's now. Queues each
/// file whose language is not known to be the one it had — no record, a name
/// another language claims now, or a language its text decides — and nothing
/// else, so an unchanged file is neither read nor counted as changed.
void WorkspaceIndex::queue_redetected(const ReadModel& model) {
    std::size_t queued = 0;
    for (const auto& file : ws_ ? ws_->files().stored() : seed_.stored()) {
        const auto at = model.file_index(file.path);
        const RecordPtr record = at ? model.records()[*at] : nullptr;
        if (record != nullptr && record->is_config()) {
            continue;
        }
        bool same = false;
        if (record != nullptr && !options_.registry->reads_text(file.path)) {
            try {
                const auto* now = detect_language(*options_.registry, file.path, file.language, {});
                same = now != nullptr && now->id() == record->extracted->summary().language;
            } catch (const core::ConfigError&) {
                same = false; // its integration reports the override
            }
        }
        if (!same && pending_.insert(file.path).second) {
            ++queued;
        }
    }
    if (queued != 0) {
        log(core::LogLevel::info, "the workspace's languages changed since the checkpoint: " +
                                      std::to_string(queued) + " files' language detected again");
    }
}

void WorkspaceIndex::adopt(cache::LoadedCheckpoint loaded) {
    std::set<std::string, std::less<>> stale;
    std::set<std::string> languages;
    for (const auto& record : loaded.state.records) {
        if (record->is_config()) {
            continue;
        }
        const auto& id = record->extracted->summary().language;
        const auto* language = options_.registry->find(id);
        if (language == nullptr ||
            language->extractor_version() != record->extracted->key.extractor_version) {
            stale.insert(record->path);
            languages.insert(id);
        }
    }
    load_.bytes = loaded.bytes;
    if (loaded.state.model == nullptr) {
        // The base lost facts some records need: the view names records that
        // are gone. Start empty; every file re-integrates, reusing every fact
        // that is left (only the missing ones parse).
        for (auto& [key, extracted] : loaded.extracted) {
            reuse_.emplace(key, std::move(extracted));
        }
        for (const auto& record : loaded.state.records) {
            if (!record->is_config()) {
                reuse_.emplace(record->extracted->key, record->extracted);
            }
        }
        for (const auto& stored : ws_ ? ws_->files().stored() : seed_.stored()) {
            pending_.insert(stored.path);
        }
        load_.stale_files = loaded.missing_facts.size();
        dirty_ = true;
        cache_complete_ = false; // a reload would hit the same gap
        log(core::LogLevel::info, std::to_string(loaded.missing_facts.size()) +
                                      " files' facts are gone from the overlay base: "
                                      "re-integrating the workspace");
        return;
    }
    const bool own = load_.source == LoadReport::Source::own;
    if (own) {
        segments_ = loaded.state.segments;
        packs_ = loaded.state.packs;
    }
    LiveIndex live(root_.string(), options_.registry);
    // A language's import resolvers and callbacks shape resolutions, not facts: under
    // other languages the saved ones may be wrong, so the graph resolves anew.
    live.adopt(loaded.state.model,
               languages_moved_ ? ResolutionLoader{} : std::move(loaded.resolutions),
               loaded.state.meta.node_end);
    pending_.insert(stale.begin(), stale.end());
    if (!loaded.state.meta.complete) {
        queue_unfinished(*loaded.state.model);
    }
    if (languages_moved_) {
        queue_redetected(*loaded.state.model);
        load_.languages_moved = true;
    }
    absorb();
    auto first = live.publish(status(), nullptr);
    committer_.run([&](Committer& committer) {
        const auto stored = own ? live.model()->lineage : 0;
        committer = {.live = std::move(live), .stored_search = stored};
    });
    held_ = HeldFiles(loaded.state.model);
    publish_signed(first);
    load_.stale_files = stale.size();
    load_.invalidated_languages.assign(languages.begin(), languages.end());
    if (!languages.empty()) {
        std::string list;
        for (const auto& l : languages) {
            list += (list.empty() ? "" : ", ") + l;
        }
        log(core::LogLevel::info, "extractor version changed for " + list + ": re-extracting " +
                                      std::to_string(stale.size()) + " files");
    }
}

/// One checkpoint, from what the owner took of the index to what it wrote.
struct WorkspaceIndex::CheckpointJob {
    cache::CheckpointState state;
    std::filesystem::path dir;
    FactsLookup base;
    cache::FaultHook fault;
    /// Encodes the search and writes, once the committer was read.
    core::BackgroundPool* writer = nullptr;
    /// A commit is about to be applied: what the committer still has to be asked
    /// for would be of another index than what was taken before it.
    std::atomic<bool> overtaken = false;
    /// The read model saved, and what the committer held when it was taken: the
    /// same one, or one with tombstones or without this search.
    std::shared_ptr<const ReadModel> model;
    std::shared_ptr<const ReadModel> held;
    /// The scores in `held` are newer than those published.
    bool reranked = false;
    /// `packs` hold the search saved for `held`'s lineage.
    bool search_stored = false;
    std::optional<LiveIndex::Resolutions> resolutions;
    std::promise<cache::Written> written;
};

namespace {

/// Files whose resolutions are encoded before a waiting commit gets its turn:
/// about 10 ms of them.
constexpr std::size_t resolution_slice = 128;

using analysis::search::SymbolSearch;

/// Whether the search a cache saved for an earlier version of `model` still does:
/// whoever loads it indexes the rows appended since by itself.
bool search_covers(const ReadModel& model) {
    if (model.saved_search.empty()) {
        return false;
    }
    try {
        std::string scratch;
        const auto rows = SymbolSearch::saved_rows(
            model.table, cache::decode_cold_block(model.saved_search, scratch));
        return model.table.size() - rows <= SymbolSearch::max_added;
    } catch (const core::Error&) {
        return false; // damaged: a new one goes in its place
    }
}

std::shared_ptr<const ReadModel> with_search(const ReadModel& model, cache::MappedSearch search) {
    auto next = std::make_shared<ReadModel>(model);
    next->saved_search = search.bytes;
    next->saved_keep = std::move(search.keep);
    return next;
}

} // namespace

void WorkspaceIndex::log_stamp() const {
    if (usage_ && !usage_->problem().empty()) {
        log(core::LogLevel::warn, "cannot stamp the cache's last use: " + usage_->problem());
    }
}

void WorkspaceIndex::restore_cache_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir / cache::last_used_file, ec)) {
        cache::ensure_private_dir(dir);
        usage_.emplace(dir, root_, options_.clock->wall_now());
        log_stamp();
    }
    // What is gone was mapped and is known here: it is written again.
    cache::forget_lost(dir, packs_);
}

void WorkspaceIndex::begin_checkpoint(core::BackgroundPool& writer) {
    if (!options_.cache_dir) {
        throw core::InvariantError("indexer::WorkspaceIndex::begin_checkpoint",
                                   "this index has no cache directory",
                                   "ask for a checkpoint only of an index that has one");
    }
    load_answers(); // a base-started index writes its own copy of the records
    restore_cache_dir(*options_.cache_dir);
    auto job = std::make_shared<CheckpointJob>();
    cache::CheckpointState& state = job->state;
    state.meta.engine_version = std::string(version_string());
    state.meta.root = root_.string();
    state.meta.epoch = epoch_;
    state.meta.sequence = sequence_ + 1;
    state.meta.complete = complete();
    state.meta.base_dir = base_ ? base_->dir().string() : std::string();
    for (const auto& language : options_.registry->languages()) {
        state.languages.emplace_back(std::string(language->id()), language->extractor_version());
    }
    state.files = ws_ ? ws_->files().stored() : seed_.stored();
    state.segments = segments_;
    state.packs = packs_;
    job->dir = *options_.cache_dir;
    job->base = base_ ? base_->lookup() : FactsLookup{};
    job->fault = options_.checkpoint_fault;
    job->writer = &writer;
    writing_ = {job, job->written.get_future(), state.meta.complete};
    dirty_ = false; // but for what changes from here on
    read_committer(job);
}

/// The read model and the resolutions are taken on the committer, a slice at a time:
/// a commit goes between two slices, and calls the rest off.
void WorkspaceIndex::read_committer(const std::shared_ptr<CheckpointJob>& job) {
    committer_.post([this, job](Committer& committer) {
        try {
            if (job->overtaken) {
                throw core::Cancelled("indexer::WorkspaceIndex",
                                      "a commit came before the checkpoint had read the index",
                                      "none: a later checkpoint saves both");
            }
            cache::CheckpointState& state = job->state;
            if (job->held == nullptr) {
                job->reranked = committer.live.rerank();
                job->held = committer.live.model();
                job->search_stored = cache::stores_search(state.packs) &&
                                     committer.stored_search == job->held->lineage;
                state.meta.node_end = committer.live.node_end();
                // Not live: the resolutions are still the loaded checkpoint's own. None at
                // all after a failed apply: the next process resolves from the records.
                const bool cached = committer.live.has_cached_resolutions();
                state.keep_resolutions = cached && cache::stores_resolutions(state.packs);
                if (!state.keep_resolutions && (committer.live.live() || cached)) {
                    job->resolutions.emplace(committer.live);
                }
            }
            if (job->resolutions && job->resolutions->encode(committer.live, resolution_slice)) {
                read_committer(job);
                return;
            }
            job->writer->submit(job->held->table.size(),
                                [job](const std::stop_token& /*stop*/) { write(*job); });
        } catch (...) {
            job->written.set_exception(std::current_exception());
        }
    });
}

/// From here on the job shares nothing that changes.
void WorkspaceIndex::write(CheckpointJob& job) {
    try {
        cache::CheckpointState& state = job.state;
        if (job.resolutions) {
            state.resolutions = job.resolutions->finish();
            job.resolutions.reset();
        }
        state.model = job.held->garbage() > compact_on_save
                          ? std::make_shared<const ReadModel>(job.held->compacted())
                          : job.held;
        job.model = state.model;
        const bool covered = search_covers(*job.model);
        state.keep_search = covered && job.search_stored;
        if (!covered) {
            state.search = cache::encode_cold_block(SymbolSearch::save(job.model->table));
        } else if (!state.keep_search) {
            state.search = std::string(job.model->saved_search);
        }
        cache::Written written =
            cache::write_checkpoint(job.dir, std::move(state), job.base, job.fault);
        if (!covered) { // the next search of this process loads it too
            job.model = with_search(*job.model, cache::map_search(job.dir, written.fingerprint));
        }
        job.written.set_value(std::move(written));
    } catch (...) {
        job.written.set_exception(std::current_exception());
    }
}

void WorkspaceIndex::overtake_checkpoint() {
    if (checkpointing()) {
        writing_.job->overtaken = true;
    }
}

std::uint64_t WorkspaceIndex::end_checkpoint() {
    Writing writing = std::exchange(writing_, {});
    const CheckpointJob& job = *writing.job;
    cache::Written written;
    try {
        written = writing.written.get();
    } catch (const core::Cancelled&) {
        dirty_ = true;
        checkpoint_not_before_ = options_.clock->now() + checkpoint_retry;
        throw;
    } catch (...) {
        dirty_ = true;
        put_off_checkpoint();
        throw;
    }
    checkpoint_pause_ = checkpoint_retry;
    segments_ = written.segments;
    packs_ = written.packs;
    last_written_ = written;
    sequence_ = written.sequence;
    own_checkpoint_ = written.fingerprint;
    last_checkpoint_ = options_.clock->now();
    cache_complete_ = writing.complete;
    SnapshotPtr relaid;
    auto model = committer_.run([&](Committer& committer) {
        LiveIndex& live = committer.live;
        committer.stored_search = job.model->lineage;
        const bool replaced = job.model != job.held && live.replace(job.held, job.model);
        if (replaced || job.reranked) {
            // The same files, without tombstones and in a newer order. Not `publish`: that
            // takes in what a writer still at work wrote since.
            const SnapshotPtr now = published_.acquire();
            relaid = live.publish(now->status(), now.get());
        }
        return live.model();
    });
    if (relaid) {
        publish_signed(relaid);
    }
    held_.relaid(std::move(model));
    replaced_ += held_.records().size(); // what was encoded, and the layout before
    if (usage_) {
        usage_->note_written(options_.clock->wall_now()); // names the root as it is now
        log_stamp();
    }
    core::release_free_heap(); // the encoded sections were a transient
    return written.bytes;
}

void WorkspaceIndex::put_off_checkpoint() {
    checkpoint_not_before_ = options_.clock->now() + checkpoint_pause_;
    checkpoint_pause_ = std::min<std::chrono::seconds>(checkpoint_pause_ * 2, checkpoint_interval);
}

std::optional<std::uint64_t> WorkspaceIndex::checkpoint() {
    if (!options_.cache_dir || !options_.write_cache) {
        return std::nullopt;
    }
    discard_rejected(); // leaves nothing to write, and nothing for the next open to trust
    std::optional<std::uint64_t> bytes;
    if (checkpointing()) {
        try {
            bytes = end_checkpoint();
        } catch (const core::Cancelled&) {
            bytes.reset(); // dirty again: written below
        }
    }
    if (dirty_) {
        begin_checkpoint(*options_.pool); // its caller waits for it
        bytes = end_checkpoint();
    }
    return bytes;
}

bool WorkspaceIndex::tend_checkpoint() {
    if (checkpointing()) {
        if (writing_.written.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return false;
        }
        try {
            end_checkpoint();
        } catch (const core::Cancelled&) {
            return false; // overtaken: again in `checkpoint_retry`
        }
        return true;
    }
    if (!dirty_ || !options_.cache_dir || !options_.write_cache) {
        return false;
    }
    const auto now = options_.clock->now();
    const bool first_complete = complete() && !cache_complete_;
    const bool due = !last_checkpoint_ || now - *last_checkpoint_ >= checkpoint_interval;
    if ((first_complete || due) && now >= checkpoint_not_before_) {
        try {
            begin_checkpoint(*options_.bulk_pool);
        } catch (...) {
            put_off_checkpoint();
            throw;
        }
    }
    return false;
}

bool WorkspaceIndex::cache_readable() const {
    std::error_code ec;
    if (!options_.cache_dir ||
        !std::filesystem::exists(*options_.cache_dir / cache::index_file, ec)) {
        return false;
    }
    try {
        const cache::CheckpointReader reader(*options_.cache_dir);
        return reader.meta().root == root_.string();
    } catch (const cache::CacheRejected&) {
        return false;
    }
}

bool WorkspaceIndex::checkpoint_lost() const {
    std::error_code ec;
    return own_checkpoint_ && !checkpointing() && options_.cache_dir &&
           !std::filesystem::exists(*options_.cache_dir / cache::index_file, ec) && !ec;
}

void WorkspaceIndex::start_writing() {
    if (checkpointing()) { // to what is gone
        overtake_checkpoint();
        try {
            end_checkpoint();
        } catch (const std::exception& e) {
            log(core::LogLevel::info, std::string("the checkpoint under way failed: ") + e.what());
        }
    }
    checkpoint_not_before_ = {};
    checkpoint_pause_ = checkpoint_retry;
    options_.write_cache = true;
    own_checkpoint_.reset(); // the file there is not this index's
    cache_complete_ = false; // or there is none: readers and reloads wait for one
    dirty_ = true;
}

} // namespace ulsp::indexer
