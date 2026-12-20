// WorkspaceIndex's checkpoint: taking a loaded one over (`adopt`), what it
// hands engine/cache to persist, and which parts it keeps from the previous
// checkpoint (facts segments, packed sections that cannot have changed). See
// docs/engine/cache.md.
#include "analysis/search/symbol_search.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/core/heap.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/version.h"
#include "workspace/read_text.hpp"

#include <set>
#include <string>
#include <utility>

namespace ulsp::indexer {

/// The checkpoint was taken part way: its file table lists every file seen, its
/// records only those integrated. The walk finds the rest unchanged on disk, so
/// nothing else would ever queue them.
void WorkspaceIndex::queue_unfinished(const ReadModel& model) {
    const auto files = ws_ ? ws_->files().stored() : seed_.stored();
    std::set<std::string, std::less<>> gone;
    for (const auto& record : model.records) {
        gone.insert(record->path);
    }
    for (const auto& file : files) {
        gone.erase(file.path);
        const auto at = model.file_index(file.path);
        if (!at || model.records[*at]->content != file.hash) {
            pending_.insert(file.path);
        }
    }
    pending_.merge(gone); // deleted before the checkpoint, its record not dropped yet
}

/// The language that would claim a recorded file now. Reading the text is
/// necessary only for a shared extension or a shebang; for a plugin's own
/// extension the name alone settles it.
namespace {
const analysis::parse::Language* redetect(const indexer::IndexOptions& options,
                                          const std::filesystem::path& root,
                                          const std::string& path) {
    if (!options.registry->reads_text(path)) {
        return indexer::detect_language(*options.registry, path, {}, {});
    }
    const auto text = workspace::read_text_if_exists(root / path);
    return indexer::detect_language(*options.registry, path, {}, text.value_or(std::string{}));
}
} // namespace

void WorkspaceIndex::adopt(cache::LoadedCheckpoint loaded) {
    std::set<std::string, std::less<>> stale;
    std::set<std::string> languages;
    for (const auto& record : loaded.state.records) {
        if (record->is_config()) {
            continue;
        }
        const auto& id = record->extracted->summary().language;
        // A file recorded with no language was unclaimed when it was indexed.
        // A newly installed plugin can claim it now. Detect from its path and
        // text (only when the extension needs it) exactly as a cold index does,
        // so a plugin's language id and grammar id may differ.
        const auto* language =
            id.empty() ? redetect(options_, root_, record->path) : options_.registry->find(id);
        if (language == nullptr ||
            language->extractor_version() != record->extracted->key.extractor_version) {
            stale.insert(record->path);
            if (!id.empty()) {
                languages.insert(id);
            }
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
    if (load_.source == LoadReport::Source::own) {
        segments_ = loaded.state.segments;
        packs_ = loaded.state.packs;
    }
    LiveIndex live(root_.string(), options_.registry);
    live.adopt(loaded.state.model, std::move(loaded.resolutions), loaded.state.meta.node_end);
    pending_.insert(stale.begin(), stale.end());
    if (!loaded.state.meta.complete) {
        queue_unfinished(*loaded.state.model);
    }
    absorb();
    auto first = live.publish(
        {epoch_, pending_.size(), ws_ != nullptr, ws_ ? ws_->files().live_count() : 0}, nullptr);
    on_committer([&] { live_ = std::move(live); });
    published_.publish(std::move(first));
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

std::optional<std::uint64_t> WorkspaceIndex::checkpoint() {
    if (!options_.cache_dir || !options_.write_cache) {
        return std::nullopt;
    }
    discard_rejected(); // leaves nothing to write, and nothing for the next open to trust
    if (!dirty_) {
        return std::nullopt;
    }
    load_answers(); // a base-started index writes its own copy of the records
    cache::CheckpointState state;
    state.meta.engine_version = std::string(version_string());
    state.meta.root = root_.string();
    state.meta.epoch = epoch_;
    state.meta.sequence = sequence_ + 1;
    state.meta.complete = complete();
    const bool written_complete = state.meta.complete;
    state.meta.base_dir = base_ ? base_->dir().string() : std::string();
    for (const auto& language : options_.registry->languages()) {
        state.languages.emplace_back(std::string(language->id()), language->extractor_version());
    }
    state.files = ws_ ? ws_->files().stored() : seed_.stored();
    state.segments = segments_;
    state.packs = packs_;
    // The read model and the resolutions are taken on the committer: nothing
    // applies while they are read, and a disk failure surfaces where the
    // caller can handle it.
    on_committer([&] {
        state.meta.node_end = live_.node_end();
        state.model = live_.model();
        if (state.model->garbage() > compact_on_save) {
            state.model = std::make_shared<const ReadModel>(state.model->compacted());
        }
        // Not live: the resolutions are still the loaded checkpoint's own. None at
        // all after a failed apply: the next process resolves from the records.
        state.keep_resolutions =
            live_.has_cached_resolutions() && cache::stores_resolutions(packs_);
        if (!state.keep_resolutions && (live_.live() || live_.has_cached_resolutions())) {
            cache::ResolutionEncoder encoder;
            live_.for_each_resolution(
                [&](const analysis::resolve::FileResolution& r) { encoder.add(r); });
            state.resolutions = encoder.finish();
        }
    });
    // The search index persists with the view, so a warm `search` never
    // rebuilds it; built on the pool while the rest is encoded and written.
    if (!state.model->saved_search.empty() && cache::stores_search(packs_)) {
        state.keep_search = true; // the model is the one this cache's search was saved for
    } else if (!state.model->saved_search.empty()) {
        state.search = std::string(state.model->saved_search);
    } else {
        std::string search;
        auto task =
            options_.pool->submit(state.model->table.size(),
                                  [&search, model = state.model](const std::stop_token& /*stop*/) {
                                      search = cache::encode_cold_block(
                                          analysis::search::SymbolSearch(model->table).save());
                                  });
        task.wait();
        state.search = std::move(search);
    }
    const cache::Written written =
        cache::write_checkpoint(*options_.cache_dir, std::move(state),
                                base_ ? base_->lookup() : FactsLookup{}, options_.checkpoint_fault);
    segments_ = written.segments;
    packs_ = written.packs;
    last_written_ = written;
    sequence_ = written.sequence;
    own_checkpoint_ = written.fingerprint;
    dirty_ = false;
    last_checkpoint_ = options_.clock->now();
    cache_complete_ = written_complete;
    if (usage_) {
        usage_->note_written(options_.clock->wall_now()); // names the root as it is now
    }
    core::release_free_heap(); // the encoded sections were a transient
    return written.bytes;
}

std::optional<std::uint64_t> WorkspaceIndex::maybe_checkpoint() {
    if (!dirty_) {
        return std::nullopt;
    }
    const bool first_complete = complete() && !cache_complete_;
    const bool due =
        !last_checkpoint_ || options_.clock->now() - *last_checkpoint_ >= checkpoint_interval;
    if (!first_complete && !due) {
        return std::nullopt;
    }
    return checkpoint();
}

} // namespace ulsp::indexer
