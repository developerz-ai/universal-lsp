// WorkspaceIndex's checkpoint: what it hands engine/cache to persist, and
// which parts it keeps from the previous checkpoint (facts segments, packed
// sections that cannot have changed). See docs/engine/cache.md.
#include "analysis/search/symbol_search.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/core/heap.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/version.h"

#include <utility>

namespace ulsp::indexer {

std::optional<std::uint64_t> WorkspaceIndex::checkpoint() {
    if (!options_.cache_dir || !options_.write_cache || !dirty_) {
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
        // Not live: the resolutions are still the loaded checkpoint's own.
        state.keep_resolutions = !live_.live() && cache::stores_resolutions(packs_);
        if (!state.keep_resolutions) {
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
