#include "engine/index/live_index.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::kNone;
using analysis::resolve::FileId;
using analysis::resolve::kNoFile;

std::shared_ptr<const analysis::resolve::FactsSource> facts_of(const FileRecord& record) {
    // The resolver shares the record's facts, it never copies them.
    return record.extracted;
}

/// Rewrites every FileId of `r` through `map` (old id -> new id).
void renumber(analysis::resolve::FileResolution& r, const std::vector<FileId>& map,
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
    for (auto& edge : r.edges) {
        edge.to.file = to(edge.to.file);
    }
}

/// Whether `record` names the nodes the graph has for `file` now.
bool same_nodes(const analysis::graph::Materializer& materializer, const FileRecord& record,
                FileId file) {
    if (materializer.node({file, kNone}) != record.file_node) {
        return false;
    }
    for (std::uint32_t d = 0; d < record.def_nodes.size(); ++d) {
        if (materializer.node({file, d}) != record.def_nodes[d]) {
            return false;
        }
    }
    return true;
}

} // namespace

LiveIndex::LiveIndex(std::string root,
                     std::shared_ptr<const analysis::parse::LanguageRegistry> languages)
    : root_(std::move(root)), languages_(std::move(languages)),
      model_(std::make_shared<const ReadModel>()) {
    if (languages_ == nullptr) {
        throw core::InvariantError("indexer::LiveIndex", "no languages",
                                   "pass the workspace's LanguageRegistry");
    }
    code_graph_ = std::make_unique<analysis::graph::CodeGraph>(*languages_, root_);
}

void LiveIndex::adopt(std::shared_ptr<const ReadModel> model, ResolutionLoader resolutions,
                      std::uint64_t node_end) {
    if (model == nullptr || node_end == 0) {
        throw core::InvariantError("indexer::LiveIndex::adopt", "no read model, or node end 0",
                                   "adopt a read model with the node end its graph had");
    }
    model_ = std::move(model);
    track_records();
    adopted_resolutions_ = std::move(resolutions);
    adopted_node_end_ = node_end;
    code_graph_.reset();
    rank_ = analysis::rank::PageRankJob{};
}

std::uint64_t LiveIndex::node_end() const noexcept {
    return code_graph_ ? code_graph_->sink().node_end() : adopted_node_end_;
}

void LiveIndex::track_records() {
    by_key_.clear();
    for (const auto& record : model_->records) {
        track(record);
    }
}

void LiveIndex::drop_graph(std::shared_ptr<const ReadModel> model) {
    model_ = std::move(model); // building the graph may have made a new one
    adopted_node_end_ = std::max(adopted_node_end_, node_end());
    adopted_resolutions_ = nullptr; // may be used up: resolve anew
    code_graph_.reset();
    rank_ = analysis::rank::PageRankJob{};
    track_records(); // the change was half in it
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
        out.push_back({target.reference, materializer.node(target.callee), target.parameter});
    }
    return out;
}

std::vector<GraphEdge> LiveIndex::edges_of(FileId file) const {
    const auto& materializer = code_graph_->materializer();
    std::vector<GraphEdge> out;
    const auto edges = code_graph_->resolver().edges(file);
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
        code_graph_ = std::make_unique<analysis::graph::CodeGraph>(*languages_, root_);
        code_graph_->begin_restore(adopted_node_end_, sources);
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
        resolutions = {};
        for (FileId f = 0; f < next; ++f) {
            code_graph_->restore_edges(f);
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
    code_graph_ = std::make_unique<analysis::graph::CodeGraph>(*languages_, root_);
    rank_ = analysis::rank::PageRankJob{};
    // Configs first: they decide how every source file's imports resolve.
    for (const bool configs : {true, false}) {
        for (const auto& record : model_->records) {
            if (record->is_config() == configs) {
                feed(*record, stats);
            }
        }
    }
    code_graph_->settle();
    rank_.update(*code_graph_);
    // Every node id changed: a new read model, from scratch.
    ReadModelChange change;
    for (const auto& record : model_->records) {
        auto now = with_nodes(*record);
        std::vector<GraphEdge> edges;
        if (!now->is_config()) {
            edges = edges_of(file_of(now->path));
        }
        change.upserts.push_back({std::move(now), std::move(edges)});
    }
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
        const auto before = model_;
        try {
            go_live(stats);
        } catch (...) {
            drop_graph(before);
            throw;
        }
    }
    return stats;
}

ApplyStats LiveIndex::apply(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                            const std::vector<std::string>& removals) {
    const auto before = model_;
    try {
        return apply_changes(upserts, removals);
    } catch (...) {
        drop_graph(before);
        throw;
    }
}

ApplyStats LiveIndex::apply_changes(const std::vector<std::shared_ptr<FileRecord>>& upserts,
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
    const auto resolved = code_graph_->settle();
    stats.files_resolved = code_graph_->resolver().files_resolved() - resolved_at_start;
    const bool rescored = rank_.update(*code_graph_);

    // The read model: every upserted record (with its node ids), and the
    // out-edges of every file that was re-resolved.
    ReadModelChange change;
    change.removals = removals;
    analysis::FlatSet<FileId> covered;
    for (const auto& record : upserts) {
        auto now = with_nodes(*record);
        std::vector<GraphEdge> edges;
        if (!now->is_config()) {
            const auto id = file_of(now->path);
            edges = edges_of(id);
            covered.insert(id);
        }
        change.upserts.push_back({std::move(now), std::move(edges)});
    }
    for (const FileId f : resolved) {
        if (!code_graph_->resolver().live(f) || covered.contains(f)) {
            continue;
        }
        const auto index = model.file_index(code_graph_->resolver().path(f));
        if (!index) {
            throw core::InvariantError("indexer::LiveIndex::apply",
                                       "re-resolved '" +
                                           std::string(code_graph_->resolver().path(f)) +
                                           "', which the read model does not hold",
                                       "keep the read model and the code graph in step");
        }
        auto record = model.records[*index];
        if (!same_nodes(code_graph_->materializer(), *record, f)) {
            // A definition whose kind settled since (an out-of-line `void a::f()`
            // whose `a` became a class) is a new node (ADR 0009).
            change.upserts.push_back({with_nodes(*record), edges_of(f)});
            continue;
        }
        auto targets = keyword_targets(f);
        if (targets != record->keyword_targets) {
            auto updated = std::make_shared<FileRecord>(*record);
            updated->keyword_targets = std::move(targets);
            record = std::move(updated);
        }
        change.upserts.push_back({std::move(record), edges_of(f)});
    }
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
    std::vector<FileId> ordinal(resolver.file_end(), kNoFile);
    std::vector<FileId> ids;
    for (const auto& record : model_->records) {
        if (record->is_config()) {
            continue;
        }
        const auto id = resolver.find(record->path);
        if (!id) {
            throw core::InvariantError("indexer::LiveIndex::resolutions",
                                       "'" + record->path + "' is not in the graph",
                                       "feed every source record before saving");
        }
        ordinal[*id] = static_cast<FileId>(ids.size());
        ids.push_back(*id);
    }
    for (const FileId id : ids) {
        auto resolution = resolver.resolution(id);
        renumber(resolution, ordinal, std::string(resolver.path(id)));
        fn(resolution);
    }
}

SnapshotPtr LiveIndex::publish(const IndexStatus& status, const IndexSnapshot* previous) const {
    return IndexSnapshot::make(model_, status, previous, languages_);
}

} // namespace ulsp::indexer
