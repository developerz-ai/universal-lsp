#include "engine/index/live_index.hpp"

#include "engine/core/error.hpp"

#include <utility>

namespace ulsp::indexer {

using analysis::extract::kNone;

LiveIndex::LiveIndex(std::string root)
    : root_(std::move(root)), code_graph_(std::make_unique<analysis::graph::CodeGraph>(root_)) {}

void LiveIndex::adopt(RecordMap records, OwnedGraph graph,
                      std::unordered_map<std::uint64_t, float> pagerank) {
    if (graph == nullptr) {
        throw core::InvariantError("indexer::LiveIndex::adopt", "no graph",
                                   "adopt records together with the graph their node ids name");
    }
    records_ = std::move(records);
    by_key_.clear();
    for (const auto& [path, record] : records_) {
        track(record);
    }
    adopted_graph_ = std::move(graph);
    adopted_rank_ = std::move(pagerank);
    code_graph_.reset();
}

const graph_lite_graph* LiveIndex::graph() const noexcept {
    return code_graph_ ? code_graph_->sink().raw() : adopted_graph_.get();
}

void LiveIndex::track(const RecordPtr& record) {
    if (record->is_config()) {
        return;
    }
    auto& entry = by_key_[record->extracted->key];
    if (entry.users++ == 0) {
        entry.extracted = record->extracted;
    }
}

void LiveIndex::untrack(const RecordPtr& record) {
    if (record->is_config()) {
        return;
    }
    const auto it = by_key_.find(record->extracted->key);
    if (it != by_key_.end() && --it->second.users == 0) {
        by_key_.erase(it);
    }
}

std::shared_ptr<const Extracted> LiveIndex::find(const analysis::extract::FactsKey& key) const {
    const auto it = by_key_.find(key);
    return it == by_key_.end() ? nullptr : it->second.extracted;
}

float LiveIndex::pagerank(std::uint64_t node) const {
    if (code_graph_) {
        return rank_.score(node);
    }
    const auto it = adopted_rank_.find(node);
    return it == adopted_rank_.end() ? 0.0F : it->second;
}

void LiveIndex::feed(const FileRecord& record, ApplyStats& stats) {
    if (record.is_config()) {
        auto set = code_graph_->set_config(record.path, record.config);
        if (!set) {
            stats.problems.push_back(set.error().what());
        }
        return;
    }
    code_graph_->upsert(record.path, record.extracted->facts);
}

RecordPtr LiveIndex::with_nodes(const FileRecord& record) const {
    auto out = std::make_shared<FileRecord>(record);
    out->file_node = 0;
    out->def_nodes.clear();
    if (record.is_config()) {
        return out;
    }
    const auto& resolver = code_graph_->resolver();
    const auto file = resolver.find(record.path);
    if (!file) {
        throw core::InvariantError("indexer::LiveIndex",
                                   "'" + record.path + "' is not in the graph",
                                   "feed every source record before reading its nodes");
    }
    const auto& materializer = code_graph_->materializer();
    out->file_node = materializer.node({*file, kNone});
    const auto defs = record.extracted->facts.defs.size();
    out->def_nodes.reserve(defs);
    for (std::uint32_t d = 0; d < defs; ++d) {
        out->def_nodes.push_back(materializer.node({*file, d}));
    }
    return out;
}

void LiveIndex::materialize(ApplyStats& stats) {
    code_graph_ = std::make_unique<analysis::graph::CodeGraph>(root_);
    rank_ = analysis::rank::PageRankJob{};
    // Configs first: they decide how every source file's imports resolve.
    for (const bool configs : {true, false}) {
        for (const auto& [path, record] : records_) {
            if (record->is_config() == configs) {
                feed(*record, stats);
            }
        }
    }
    stats.materialized = true;
}

ApplyStats LiveIndex::apply(std::vector<std::shared_ptr<FileRecord>> upserts,
                            const std::vector<std::string>& removals) {
    ApplyStats stats;
    const bool rebuild = !code_graph_;
    for (const std::string& path : removals) {
        const auto it = records_.find(path);
        if (it == records_.end()) {
            throw core::InvariantError("indexer::LiveIndex::apply",
                                       "removing '" + path + "', which is not indexed",
                                       "remove only paths a record exists for");
        }
        if (!rebuild) {
            if (it->second->is_config()) {
                code_graph_->remove_config(path);
            } else {
                code_graph_->remove(path);
            }
        }
        untrack(it->second);
        records_.erase(it);
        ++stats.removed;
    }
    std::vector<std::string> changed;
    for (auto& record : upserts) {
        if (const auto it = records_.find(record->path); it != records_.end()) {
            untrack(it->second);
        }
        changed.push_back(record->path);
        RecordPtr frozen = std::move(record);
        track(frozen);
        records_.insert_or_assign(frozen->path, std::move(frozen));
        ++stats.upserted;
    }
    if (rebuild) {
        materialize(stats);
        adopted_graph_.reset();
        adopted_rank_.clear();
    } else {
        for (const bool configs : {true, false}) {
            for (const std::string& path : changed) {
                const auto& record = records_.at(path);
                if (record->is_config() == configs) {
                    feed(*record, stats);
                }
            }
        }
    }
    const auto resolved_before = code_graph_->resolver().stats().files_resolved;
    code_graph_->settle();
    stats.files_resolved = code_graph_->resolver().stats().files_resolved - resolved_before;

    // Node ids: every record after a rebuild, the changed ones otherwise (a
    // kept file keeps its nodes — the materializer diffs by symbol key).
    if (rebuild) {
        for (auto& [path, record] : records_) {
            record = with_nodes(*record);
        }
    } else {
        for (const std::string& path : changed) {
            auto& record = records_.at(path);
            record = with_nodes(*record);
        }
    }
    rank_.update(*code_graph_);
    return stats;
}

SnapshotPtr LiveIndex::publish(IndexStatus status) const {
    std::vector<RecordPtr> records;
    records.reserve(records_.size());
    for (const auto& [path, record] : records_) {
        records.push_back(record);
    }
    return IndexSnapshot::build({std::move(records), graph(),
                                 [this](std::uint64_t node) { return pagerank(node); },
                                 std::move(status)});
}

} // namespace ulsp::indexer
