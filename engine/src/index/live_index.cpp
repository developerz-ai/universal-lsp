#include "engine/index/live_index.hpp"

#include "engine/core/error.hpp"
#include "index/saved_index.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::kNone;
using analysis::resolve::FileId;
using analysis::resolve::kNoFile;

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

std::string unusable(const core::Error& why) {
    return std::string("cached resolutions unusable, re-resolving every file: ") + why.what();
}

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
    adopted_resolutions_ = std::move(resolutions);
    adopted_node_end_ = node_end;
    stored_.reset();
    code_graph_.reset();
    rank_ = analysis::rank::PageRankJob{};
}

std::uint64_t LiveIndex::node_end() const noexcept {
    return code_graph_ ? code_graph_->sink().node_end() : adopted_node_end_;
}

void LiveIndex::drop_graph(std::shared_ptr<const ReadModel> model) {
    model_ = std::move(model); // building the graph may have made a new one
    adopted_node_end_ = std::max(adopted_node_end_, node_end());
    adopted_resolutions_ = nullptr; // may be what is wrong: resolve anew
    stored_.reset();
    code_graph_.reset();
    rank_ = analysis::rank::PageRankJob{};
}

void LiveIndex::feed(const FileRecord& record, ApplyStats& stats) {
    if (record.is_config()) {
        stats.read_again(record.path);
        if (auto set = code_graph_->set_config(record.path, record.config); !set) {
            stats.problems.push_back({set.error().what(), record.path});
        }
        return;
    }
    code_graph_->upsert(record.path, record.extracted);
}

analysis::resolve::FileId LiveIndex::file_of(const std::string& path) const {
    const auto file = code_graph_->resolver().find(path);
    if (!file) {
        throw core::InvariantError("indexer::LiveIndex", "'" + path + "' is not in the graph",
                                   "feed every source record before reading its nodes");
    }
    return *file;
}

RecordPtr LiveIndex::with_nodes(const FileRecord& record, ResolvedTables resolved) const {
    auto out = std::make_shared<FileRecord>(record);
    out->file_node = 0;
    out->def_nodes.clear();
    if (record.is_config()) {
        return out;
    }
    const auto file = file_of(record.path);
    const auto& materializer = code_graph_->materializer();
    out->file_node = materializer.node({file, kNone});
    out->resolved = std::move(resolved);
    const auto defs = record.extracted->summary().defs;
    out->def_nodes.reserve(defs);
    for (std::uint32_t d = 0; d < defs; ++d) {
        out->def_nodes.push_back(materializer.node({file, d}));
    }
    return out;
}

ResolvedTables LiveIndex::resolved_tables(FileId file) const {
    const auto& materializer = code_graph_->materializer();
    ResolvedTables out;
    for (const auto& target : code_graph_->resolver().keyword_targets(file)) {
        out.keyword_targets.push_back(
            {target.reference, materializer.node(target.callee), target.parameter});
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

bool LiveIndex::attach(ApplyStats& stats, const std::stop_token& stop) {
    if (!adopted_resolutions_) {
        return false;
    }
    const auto check = [&stop] {
        if (stop.stop_requested()) {
            throw core::Cancelled("indexer::LiveIndex::attach", "stopped while going live",
                                  "none: the index is closing, or drops its cache");
        }
    };
    try {
        check();
        stored_ = adopted_resolutions_();
        check();
        if (!stored_) {
            return false;
        }
        auto saved = std::make_shared<const SavedIndex>(model_, stored_, adopted_node_end_);
        code_graph_ = std::make_unique<analysis::graph::CodeGraph>(*languages_, root_);
        for (const auto& record : model_->records()) {
            if (record->is_config()) {
                if (auto set = code_graph_->restore_config(record->path, record->config); !set) {
                    stats.problems.push_back({set.error().what(), record->path});
                }
            }
        }
        check();
        code_graph_->attach(std::move(saved));
    } catch (const core::Cancelled&) {
        throw;
    } catch (const core::Error& e) {
        code_graph_.reset();
        stored_.reset();
        stats.resolution_fallback = unusable(e);
        stats.problems.push_back({stats.resolution_fallback});
        return false;
    }
    std::vector<float> scores(adopted_node_end_, 0.0F);
    const auto& table = model_->table;
    for (analysis::index::Row r = 0; r < table.size(); ++r) {
        if (table.live(r)) {
            scores.at(model_->node_id(r)) = table.pr_score[r];
        }
    }
    rank_ = analysis::rank::PageRankJob{};
    rank_.restore(std::move(scores), *code_graph_);
    check();
    stats.restored = true;
    return true;
}

std::vector<FileId> LiveIndex::settle(ApplyStats& stats) {
    const auto before = code_graph_->resolver().files_resolved();
    auto resolved = code_graph_->settle();
    stats.files_resolved += code_graph_->resolver().files_resolved() - before;
    for (const auto& problem : code_graph_->problems()) {
        stats.problems.push_back({problem});
    }
    return resolved;
}

void LiveIndex::materialize(ApplyStats& stats) {
    code_graph_ = std::make_unique<analysis::graph::CodeGraph>(*languages_, root_);
    rank_ = analysis::rank::PageRankJob{};
    // Configs first: they decide how every source file's imports resolve.
    for (const bool configs : {true, false}) {
        for (const auto& record : model_->records()) {
            if (record->is_config() == configs) {
                feed(*record, stats);
            }
        }
    }
    settle(stats);
    rank_.update(*code_graph_);
    // Every node id changed: a new read model, from scratch.
    ReadModelChange change;
    for (const auto& record : model_->records()) {
        if (record->is_config()) {
            change.upserts.push_back({with_nodes(*record, {}), {}});
            continue;
        }
        const auto id = file_of(record->path);
        change.upserts.push_back({with_nodes(*record, resolved_tables(id)), edges_of(id)});
    }
    change.pagerank = [this](std::uint64_t id) { return rank_.score(id); };
    ReadModel fresh;
    fresh.apply(change);
    model_ = std::make_shared<const ReadModel>(std::move(fresh));
    stats.files_republished += change.upserts.size();
    stats.materialized = true;
}

void LiveIndex::go_live(ApplyStats& stats, const std::stop_token& stop) {
    if (!attach(stats, stop)) {
        if (stats.resolution_fallback.empty() && !model_->records().empty()) {
            stats.resolution_fallback = "no saved resolutions for the adopted index";
        }
        materialize(stats);
    }
    adopted_resolutions_ = nullptr;
}

ApplyStats LiveIndex::prepare(const std::stop_token& stop) {
    ApplyStats stats;
    if (!code_graph_ && !stop.stop_requested()) {
        const auto before = model_;
        try {
            go_live(stats, stop);
        } catch (const core::Cancelled&) {
            code_graph_.reset(); // half built; what it is built from is untouched
            stored_.reset();
            stats = {};
        } catch (...) {
            auto loader = std::move(adopted_resolutions_);
            drop_graph(before);
            adopted_resolutions_ = std::move(loader); // the next apply can retry preparation
            throw;
        }
    }
    return stats;
}

ApplyStats LiveIndex::apply(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                            const std::vector<std::string>& removals) {
    if (upserts.empty() && removals.empty()) {
        return {};
    }
    const auto before = model_;
    const auto resolved_before = code_graph_ ? code_graph_->resolver().files_resolved() : 0;
    ApplyStats first;
    try {
        apply_changes(upserts, removals, first);
        return first;
    } catch (const core::Error& e) {
        const bool saved = stored_ != nullptr;
        // Lazy reads can fail after some files have already run through the resolver.
        if (saved) {
            first.files_resolved = code_graph_->resolver().files_resolved() - resolved_before;
        }
        drop_graph(before);
        if (!saved) {
            throw;
        }
        first.resolution_fallback = unusable(e);
    } catch (...) {
        drop_graph(before);
        throw;
    }
    try {
        ApplyStats stats;
        apply_changes(upserts, removals, stats);
        stats.files_resolved += first.files_resolved;
        stats.files_republished += first.files_republished;
        stats.resolution_fallback = std::move(first.resolution_fallback);
        stats.problems.push_back({stats.resolution_fallback});
        return stats;
    } catch (...) {
        drop_graph(before);
        throw;
    }
}

void LiveIndex::apply_changes(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                              const std::vector<std::string>& removals, ApplyStats& stats) {
    if (!code_graph_) {
        go_live(stats, {});
    }
    const auto changed_at_start = analysis::rank::PageRankJob::changes(*code_graph_);
    const auto& model = *model_;
    for (const std::string& path : removals) {
        const auto index = model.file_index(path);
        if (!index) {
            throw core::InvariantError("indexer::LiveIndex::apply",
                                       "removing '" + path + "', which is not indexed",
                                       "remove only paths a record exists for");
        }
        if (model.records()[*index]->is_config()) {
            code_graph_->remove_config(path);
            stats.read_again(path);
        } else {
            code_graph_->remove(path);
        }
        ++stats.removed;
    }
    stats.upserted += upserts.size();
    for (const bool configs : {true, false}) {
        for (const auto& record : upserts) {
            if (record->is_config() == configs) {
                feed(*record, stats);
            }
        }
    }
    const auto resolved = settle(stats);
    const bool rescored = rank_.update_after(*code_graph_, changed_at_start);

    // The read model: every upserted record (with its node ids), and the
    // out-edges of every file that was re-resolved.
    ReadModelChange change;
    change.removals = removals;
    const analysis::FlatSet<FileId> fresh(resolved.begin(), resolved.end());
    analysis::FlatSet<FileId> covered;
    for (const auto& record : upserts) {
        if (record->is_config()) {
            change.upserts.push_back({with_nodes(*record, {}), {}});
            continue;
        }
        const auto id = file_of(record->path);
        covered.insert(id);
        const auto old = model.file_index(record->path);
        if (!fresh.contains(id) && !old) {
            throw core::InvariantError("indexer::LiveIndex::apply",
                                       "'" + record->path + "' is new and was not resolved",
                                       "mark a file dirty when it is first fed");
        }
        change.upserts.push_back(
            {with_nodes(*record,
                        fresh.contains(id) ? resolved_tables(id) : model.records()[*old]->resolved),
             edges_of(id)});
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
        auto record = model.records()[*index];
        auto tables = resolved_tables(f);
        if (!same_nodes(code_graph_->materializer(), *record, f)) {
            // A definition whose kind settled since (an out-of-line `void a::f()`
            // whose `a` became a class) is a new node (ADR 0009).
            change.upserts.push_back({with_nodes(*record, std::move(tables)), edges_of(f)});
            continue;
        }
        if (tables != record->resolved) {
            auto updated = std::make_shared<FileRecord>(*record);
            updated->resolved = std::move(tables);
            record = std::move(updated);
        }
        change.upserts.push_back({std::move(record), edges_of(f)});
    }
    change.pagerank = [this](std::uint64_t id) { return rank_.score(id); };
    change.rescored = rescored;
    ReadModel next = model;
    next.apply(change);
    stats.files_republished += change.upserts.size() + change.removals.size();
    if (next.garbage() >= compact_at) {
        next = next.compacted();
        stats.compacted = true;
    }
    if (stored_) {
        // Inspect saved ordinals without opening their bodies, even for files never touched.
        const auto& resolver = code_graph_->resolver();
        for (FileId f = 0; f < stored_->files(); ++f) {
            stats.resolutions_reused += resolver.live(f) && resolver.as_saved(f) ? 1U : 0U;
        }
    }
    model_ = std::make_shared<const ReadModel>(std::move(next));
}

bool LiveIndex::rerank() {
    if (!code_graph_ || !rank_.update(*code_graph_)) {
        return false;
    }
    ReadModel next = *model_;
    next.rescore([this](std::uint64_t id) { return rank_.score(id); });
    model_ = std::make_shared<const ReadModel>(std::move(next));
    return true;
}

bool LiveIndex::replace(const std::shared_ptr<const ReadModel>& held,
                        std::shared_ptr<const ReadModel> next) {
    if (next == nullptr || next->records().size() != held->records().size()) {
        throw core::InvariantError("indexer::LiveIndex::replace",
                                   "no read model, or one of other files",
                                   "replace a read model by the same one laid out anew");
    }
    if (model_ != held) {
        return false;
    }
    model_ = std::move(next);
    return true;
}

LiveIndex::Resolutions::Resolutions(const LiveIndex& live) : encoder_(begin(live)) {}

cache::ResolutionEncoder LiveIndex::Resolutions::begin(const LiveIndex& live) {
    std::vector<FileId> moved;
    auto stored = live.stored_;
    if (live.code_graph_) {
        const auto& resolver = live.code_graph_->resolver();
        ordinal_.assign(resolver.file_end(), kNoFile);
        for (const auto& record : live.model_->records()) {
            if (!record->is_config()) {
                const auto id = live.file_of(record->path);
                ordinal_[id] = static_cast<FileId>(ids_.size());
                ids_.push_back(id);
            }
        }
        if (stored) {
            moved.assign(ordinal_.begin(), ordinal_.begin() + stored->files());
        }
    } else if (live.adopted_resolutions_) { // the cache's own, all of them
        stored = live.adopted_resolutions_();
        ids_.resize(stored->files());
        std::iota(ids_.begin(), ids_.end(), 0);
        moved = ids_;
    }
    if (!stored) {
        return {};
    }
    return {std::move(stored), std::move(moved)};
}

bool LiveIndex::Resolutions::encode(const LiveIndex& live, std::size_t files) {
    // A kept one is some bytes to copy.
    constexpr std::size_t kept_for_one = 64;
    for (std::size_t left = files * kept_for_one; next_ < ids_.size() && left != 0; ++next_) {
        const auto id = ids_[next_];
        if (!live.code_graph_ || live.code_graph_->resolver().as_saved(id)) {
            encoder_.keep(id);
            --left;
            continue;
        }
        const auto& resolver = live.code_graph_->resolver();
        auto resolution = resolver.resolution(id);
        renumber(resolution, ordinal_, std::string(resolver.path(id)));
        encoder_.add(resolution);
        left -= std::min(left, kept_for_one);
    }
    return next_ < ids_.size();
}

SnapshotPtr LiveIndex::publish(const IndexStatus& status, const IndexSnapshot* previous) const {
    return IndexSnapshot::make(model_, status, previous, languages_);
}

} // namespace ulsp::indexer
