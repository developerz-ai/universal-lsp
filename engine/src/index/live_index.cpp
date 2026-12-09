#include "engine/index/live_index.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::kNone;
using analysis::resolve::FileId;
using analysis::resolve::kNoFile;
using analysis::resolve::ResolvedEdge;

std::shared_ptr<const analysis::resolve::FactsSource> facts_of(const FileRecord& record) {
    // The resolver shares the record's facts, it never copies them.
    return record.extracted;
}

/// Rewrites import targets through `map` (resolver id -> checkpoint ordinal).
void renumber_imports(analysis::resolve::FileResolution& r, const std::vector<FileId>& map,
                      const std::string& path) {
    const auto to = [&](FileId id) {
        if (id >= map.size() || map[id] == kNoFile) {
            throw core::InvariantError("indexer::LiveIndex",
                                       "a resolution of '" + path + "' names file id " +
                                           std::to_string(id) + ", which is not indexed",
                                       "persist resolutions of live files only");
        }
        return map[id];
    };
    for (auto& import : r.imports) {
        for (auto& target : import.targets) {
            target = to(target);
        }
    }
}

std::vector<ResolvedEdge> checkpoint_edges(const ReadModel& model, std::size_t file,
                                           std::span<const FileId> ordinals) {
    std::vector<ResolvedEdge> edges;
    const auto add = [&](std::uint32_t from, std::uint32_t def) {
        for (const auto edge : model.graph.out(from)) {
            const auto target = model.graph.ref(edge.node);
            if (target.file >= ordinals.size() || ordinals[target.file] == kNoFile) {
                throw core::InvariantError("indexer::LiveIndex::checkpoint_edges",
                                           "an edge targets a record without a source ordinal",
                                           "persist records and edges from the same read model");
            }
            const auto to_def = target.row == kNoIndex ? kNone : model.row_def.at(target.row);
            edges.push_back({def,
                             {ordinals[target.file], to_def},
                             edge.kind,
                             edge.provenance,
                             edge.candidates});
        }
    };
    const auto& record = *model.records[file];
    for (std::uint32_t def = 0; def < record.def_nodes.size(); ++def) {
        const auto node = model.graph.dense(record.def_nodes[def]);
        if (!node) {
            throw core::InvariantError("indexer::LiveIndex::checkpoint_edges",
                                       "'" + record.path + "' has a definition without a node",
                                       "persist records and edges from the same read model");
        }
        add(*node, def);
    }
    add(model.file_node[file], kNone);
    std::ranges::sort(edges);
    return edges;
}

} // namespace

LiveIndex::LiveIndex(std::string root)
    : root_(std::move(root)), model_(std::make_shared<const ReadModel>()),
      code_graph_(std::make_unique<analysis::graph::CodeGraph>(root_)) {}

void LiveIndex::adopt(std::shared_ptr<const ReadModel> model, ResolutionLoader resolutions,
                      std::uint64_t node_end) {
    if (model == nullptr || node_end == 0) {
        throw core::InvariantError("indexer::LiveIndex::adopt", "no read model, or node end 0",
                                   "adopt a read model with the node end its graph had");
    }
    model_ = std::move(model);
    by_key_.clear();
    for (const auto& record : model_->records) {
        track(record);
    }
    adopted_resolutions_ = std::move(resolutions);
    adopted_node_end_ = node_end;
    code_graph_.reset();
    rank_ = analysis::rank::PageRankJob{};
}

std::uint64_t LiveIndex::node_end() const noexcept {
    return code_graph_ ? code_graph_->sink().node_end() : adopted_node_end_;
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

void LiveIndex::feed(const FileRecord& record, ApplyStats& stats) {
    if (record.is_config()) {
        auto set = code_graph_->set_config(record.path, record.config);
        if (!set) {
            stats.problems.push_back(set.error().what());
        }
        return;
    }
    code_graph_->upsert(record.path, facts_of(record));
}

analysis::resolve::FileId LiveIndex::file_of(const std::string& path) const {
    const auto file = code_graph_->resolver().find(path);
    if (!file) {
        throw core::InvariantError("indexer::LiveIndex", "'" + path + "' is not in the graph",
                                   "feed every source record before reading its nodes");
    }
    return *file;
}

RecordPtr LiveIndex::with_nodes(const FileRecord& record) const {
    auto out = std::make_shared<FileRecord>(record);
    out->file_node = 0;
    out->def_nodes.clear();
    if (record.is_config()) {
        return out;
    }
    const auto file = file_of(record.path);
    const auto& materializer = code_graph_->materializer();
    out->file_node = materializer.node({file, kNone});
    out->keyword_targets = keyword_targets(file);
    const auto defs = record.extracted->summary().defs;
    out->def_nodes.reserve(defs);
    for (std::uint32_t d = 0; d < defs; ++d) {
        out->def_nodes.push_back(materializer.node({file, d}));
    }
    return out;
}

std::vector<KeywordTarget> LiveIndex::keyword_targets(FileId file) const {
    const auto& materializer = code_graph_->materializer();
    std::vector<KeywordTarget> out;
    for (const auto& target : code_graph_->resolver().keyword_targets(file)) {
        out.push_back({target.reference, materializer.node(target.parameter)});
    }
    return out;
}

std::vector<GraphEdge> LiveIndex::edges_of(FileId file, std::span<const ResolvedEdge> edges) const {
    const auto& materializer = code_graph_->materializer();
    std::vector<GraphEdge> out;
    out.reserve(edges.size());
    for (const auto& e : edges) {
        out.push_back({materializer.node({file, e.from_def}), materializer.node(e.to), e.kind,
                       e.provenance, e.candidates});
    }
    return out;
}

bool LiveIndex::restore(ApplyStats& stats) {
    if (!adopted_resolutions_) {
        return false;
    }
    try {
        auto resolutions = adopted_resolutions_();
        std::size_t sources = 0;
        for (const auto& record : model_->records) {
            sources += record->is_config() ? 0U : 1U;
        }
        if (resolutions.size() != sources) {
            throw core::InvariantError("indexer::LiveIndex::restore",
                                       std::to_string(resolutions.size()) +
                                           " cached resolutions for " + std::to_string(sources) +
                                           " source files",
                                       "save one resolution per source record");
        }
        code_graph_ = std::make_unique<analysis::graph::CodeGraph>(root_);
        code_graph_->begin_restore(adopted_node_end_, sources, model_->table.live_count());
        for (const auto& record : model_->records) {
            if (record->is_config()) {
                if (auto set = code_graph_->restore_config(record->path, record->config); !set) {
                    stats.problems.push_back(set.error().what());
                }
            }
        }
        FileId next = 0;
        for (const auto& record : model_->records) {
            if (record->is_config()) {
                continue;
            }
            const FileId id =
                code_graph_->restore(record->path, facts_of(*record), std::move(resolutions[next]),
                                     record->file_node, record->def_nodes);
            if (id != next) {
                throw core::InvariantError("indexer::LiveIndex::restore",
                                           "'" + record->path + "' restored as file id " +
                                               std::to_string(id) + ", not " + std::to_string(next),
                                           "restore into a fresh CodeGraph, in path order");
            }
            ++next;
        }
        for (FileId f = 0; f < next; ++f) {
            const auto edges = std::move(resolutions[f].edges);
            code_graph_->restore_edges(f, edges);
        }
        code_graph_->finish_restore();
    } catch (const core::Error& e) {
        stats.problems.push_back(std::string("cached resolutions unusable, "
                                             "re-resolving every file: ") +
                                 e.what());
        code_graph_.reset();
        return false;
    }
    analysis::FlatMap<std::uint64_t, float> scores;
    const auto& table = model_->table;
    for (analysis::index::Row r = 0; r < table.size(); ++r) {
        if (table.live(r)) {
            scores.emplace(table.node_id[r], table.pr_score[r]);
        }
    }
    rank_ = analysis::rank::PageRankJob{};
    rank_.restore(std::move(scores), *code_graph_);
    stats.restored = true;
    return true;
}

void LiveIndex::materialize(ApplyStats& stats) {
    code_graph_ = std::make_unique<analysis::graph::CodeGraph>(root_);
    rank_ = analysis::rank::PageRankJob{};
    // Configs first: they decide how every source file's imports resolve.
    for (const bool configs : {true, false}) {
        for (const auto& record : model_->records) {
            if (record->is_config() == configs) {
                feed(*record, stats);
            }
        }
    }
    // Every node id changed: a new read model, from scratch.
    ReadModelChange change;
    change.upserts.reserve(model_->records.size());
    for (const auto& record : model_->records) {
        if (record->is_config()) {
            change.upserts.push_back({with_nodes(*record), {}});
        }
    }
    code_graph_->settle([&](FileId file, std::span<const ResolvedEdge> edges) {
        const auto path = code_graph_->resolver().path(file);
        const auto index = model_->file_index(path);
        if (!index) {
            throw core::InvariantError("indexer::LiveIndex::materialize",
                                       "'" + std::string(path) + "' has no source record",
                                       "feed only records in the current read model");
        }
        change.upserts.push_back({with_nodes(*model_->records[*index]), edges_of(file, edges)});
    });
    rank_.update(*code_graph_);
    change.pagerank = [this](std::uint64_t id) { return rank_.score(id); };
    ReadModel fresh;
    fresh.apply(change);
    model_ = std::make_shared<const ReadModel>(std::move(fresh));
    stats.materialized = true;
}

void LiveIndex::go_live(ApplyStats& stats) {
    if (!restore(stats)) {
        materialize(stats);
    }
    adopted_resolutions_ = nullptr;
}

ApplyStats LiveIndex::prepare() {
    ApplyStats stats;
    if (!code_graph_) {
        go_live(stats);
    }
    return stats;
}

ApplyStats LiveIndex::apply(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                            const std::vector<std::string>& removals) {
    ApplyStats stats;
    if (!code_graph_) {
        go_live(stats);
    }
    const auto resolved_at_start = code_graph_->resolver().files_resolved();
    const auto& model = *model_;
    for (const std::string& path : removals) {
        const auto index = model.file_index(path);
        if (!index) {
            throw core::InvariantError("indexer::LiveIndex::apply",
                                       "removing '" + path + "', which is not indexed",
                                       "remove only paths a record exists for");
        }
        const RecordPtr& old = model.records[*index];
        if (old->is_config()) {
            code_graph_->remove_config(path);
        } else {
            code_graph_->remove(path);
        }
        untrack(old);
        ++stats.removed;
    }
    for (const auto& record : upserts) {
        if (const auto index = model.file_index(record->path)) {
            untrack(model.records[*index]);
        }
        track(record);
        ++stats.upserted;
    }
    for (const bool configs : {true, false}) {
        for (const auto& record : upserts) {
            if (record->is_config() == configs) {
                feed(*record, stats);
            }
        }
    }
    // The read model consumes every changed source while its resolution is
    // available. Configs do not resolve, so add their updates first.
    ReadModelChange change;
    change.removals = removals;
    change.upserts.reserve(upserts.size());
    analysis::FlatMap<FileId, const FileRecord*> pending;
    for (const auto& record : upserts) {
        if (record->is_config()) {
            change.upserts.push_back({with_nodes(*record), {}});
        } else if (!pending.emplace(file_of(record->path), record.get()).second) {
            throw core::InvariantError("indexer::LiveIndex::apply",
                                       "'" + record->path + "' was upserted twice",
                                       "upsert each source once per commit");
        }
    }
    code_graph_->settle([&](FileId file, std::span<const ResolvedEdge> edges) {
        if (const auto entry = pending.find(file); entry != pending.end()) {
            change.upserts.push_back({with_nodes(*entry->second), edges_of(file, edges)});
            pending.erase(entry);
            return;
        }
        const auto path = code_graph_->resolver().path(file);
        const auto index = model.file_index(path);
        if (!index) {
            throw core::InvariantError("indexer::LiveIndex::apply",
                                       "re-resolved '" + std::string(path) +
                                           "', which the read model does not hold",
                                       "keep the read model and the code graph in step");
        }
        auto record = model.records[*index];
        auto targets = keyword_targets(file);
        if (targets != record->keyword_targets) {
            auto updated = std::make_shared<FileRecord>(*record);
            updated->keyword_targets = std::move(targets);
            record = std::move(updated);
        }
        change.upserts.push_back({std::move(record), edges_of(file, edges)});
    });
    if (!pending.empty()) {
        throw core::InvariantError("indexer::LiveIndex::apply", "an upserted file did not resolve",
                                   "settle every changed source before publishing");
    }
    stats.files_resolved = code_graph_->resolver().files_resolved() - resolved_at_start;
    const bool rescored = rank_.update(*code_graph_);

    change.pagerank = [this](std::uint64_t id) { return rank_.score(id); };
    change.rescored = rescored;
    stats.files_republished = change.upserts.size() + change.removals.size();
    ReadModel next = model;
    next.apply(change);
    if (next.garbage() >= compact_at) {
        next = next.compacted();
        stats.compacted = true;
    }
    model_ = std::make_shared<const ReadModel>(std::move(next));
    return stats;
}

void LiveIndex::for_each_resolution(
    const std::function<void(const analysis::resolve::FileResolution&)>& fn) const {
    if (!code_graph_) {
        if (adopted_resolutions_) {
            for (const auto& p : adopted_resolutions_()) {
                fn(p);
            }
        }
        return;
    }
    const auto& resolver = code_graph_->resolver();
    std::vector<FileId> resolver_ordinals(resolver.file_end(), kNoFile);
    std::vector<FileId> record_ordinals(model_->records.size(), kNoFile);
    std::vector<FileId> sources(model_->records.size(), kNoFile);
    FileId next = 0;
    for (std::size_t i = 0; i < model_->records.size(); ++i) {
        const auto& record = model_->records[i];
        if (record->is_config()) {
            continue;
        }
        const auto id = file_of(record->path);
        sources[i] = id;
        resolver_ordinals[id] = next;
        record_ordinals[i] = next++;
    }
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const auto id = sources[i];
        if (id != kNoFile) {
            auto resolution = resolver.resolution_metadata(id);
            renumber_imports(resolution, resolver_ordinals, model_->records[i]->path);
            resolution.edges = checkpoint_edges(*model_, i, record_ordinals);
            fn(resolution);
        }
    }
}

SnapshotPtr LiveIndex::publish(const IndexStatus& status, const IndexSnapshot* previous) const {
    return IndexSnapshot::make(model_, status, previous);
}

} // namespace ulsp::indexer
