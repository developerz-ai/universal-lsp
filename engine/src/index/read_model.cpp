#include "engine/index/read_model.hpp"

#include "analysis/support/strings.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;

core::InvariantError disagree(const std::string& problem) {
    return {"indexer::ReadModel::apply", problem,
            "the change disagrees with the read model; rebuild the index "
            "(`ulsp index --rebuild`)"};
}

/// Graph-lite ids of a source record's nodes: the file's, then each definition's.
std::vector<std::uint64_t> nodes_of(const FileRecord& r) {
    std::vector<std::uint64_t> out;
    if (r.is_config()) {
        return out;
    }
    out.reserve(r.def_nodes.size() + 1);
    out.push_back(r.file_node);
    out.insert(out.end(), r.def_nodes.begin(), r.def_nodes.end());
    return out;
}

/// Accumulates edges into one immutable block per commit and direction.
class BlockWriter {
public:
    QueryGraph::Adj add(std::uint32_t block, const std::vector<QueryEdge>& edges) {
        const auto offset = static_cast<std::uint32_t>(block_->owned.size());
        block_->owned.insert(block_->owned.end(), edges.begin(), edges.end());
        return {block, offset, static_cast<std::uint32_t>(edges.size())};
    }

    std::shared_ptr<const EdgeBlock> finish() {
        block_->records = EdgeRecords(block_->owned);
        return std::move(block_);
    }

private:
    std::shared_ptr<EdgeBlock> block_ = std::make_shared<EdgeBlock>();
};

} // namespace

std::uint64_t ReadModel::next_lineage() noexcept {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

std::optional<std::uint32_t> RecordList::find(std::string_view path) const {
    const auto it = std::lower_bound(
        records_.begin(), records_.end(), path,
        [](const RecordPtr& r, std::string_view p) { return std::string_view(r->path) < p; });
    if (it == records_.end() || (*it)->path != path) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(it - records_.begin());
}

std::vector<std::string> RecordList::doc_heads(std::string_view path) const {
    const auto at = find(path);
    return !at || records_[*at]->is_config() ? std::vector<std::string>{}
                                             : records_[*at]->extracted->doc_heads();
}

void ReadModel::set_records(std::vector<RecordPtr> records) {
    records_ = std::make_shared<const RecordList>(std::move(records));
    table.set_docs(records_);
}

std::vector<GraphEdge> ReadModel::out_edges(const FileRecord& record) const {
    std::vector<GraphEdge> out;
    for (const auto id : nodes_of(record)) {
        const auto node = graph.dense(id);
        if (!node) {
            continue;
        }
        for (const QueryEdge& e : graph.out(*node)) {
            out.push_back({id, graph.id(e.node), e.kind, e.provenance, e.candidates});
        }
    }
    return out;
}

void ReadModel::apply(const ReadModelChange& change) {
    // ---- 1. the new record list, and what each changed path held before
    std::map<std::string_view, const FileUpdate*> updates;
    for (const auto& u : change.upserts) {
        if (u.record == nullptr || !updates.emplace(u.record->path, &u).second) {
            throw disagree("an upsert without a record, or a path upserted twice");
        }
    }
    analysis::FlatSet<std::string_view> removed(change.removals.begin(), change.removals.end());
    std::vector<RecordPtr> next;
    next.reserve(this->records().size() + updates.size());
    std::vector<RecordPtr> gone_records;
    std::map<std::string_view, RecordPtr> before; // changed path -> previous record
    bool shifted = false;
    auto pending = updates.begin();
    const auto add_new_before = [&](std::string_view limit) {
        while (pending != updates.end() && pending->first < limit) {
            next.push_back(pending->second->record);
            ++pending;
            shifted = true;
        }
    };
    for (const auto& r : this->records()) {
        add_new_before(r->path);
        const bool upserted = pending != updates.end() && pending->first == r->path;
        if (removed.erase(r->path) != 0) {
            if (upserted) {
                throw disagree("'" + r->path + "' is both removed and upserted");
            }
            gone_records.push_back(r);
            shifted = true;
            continue;
        }
        if (upserted) {
            before.emplace(pending->first, r);
            next.push_back(pending->second->record);
            ++pending;
            continue;
        }
        next.push_back(r);
    }
    while (pending != updates.end()) {
        next.push_back(pending->second->record);
        ++pending;
        shifted = true;
    }
    if (!removed.empty()) {
        throw disagree("removing '" + std::string(*removed.begin()) + "', which is not indexed");
    }
    set_records(std::move(next));
    const auto& records = this->records();

    // ---- 2. nodes whose out-edges change (sources), the targets of those
    // edges, old and new (affected), nodes that die (gone). Most of a saved
    // file's nodes keep their edges, and a target such as a test framework's
    // `expect` has an in-edge per use: it is read only when a caller's own edges changed.
    analysis::FlatSet<std::uint32_t> sources;
    analysis::FlatSet<std::uint32_t> affected;
    analysis::FlatSet<std::uint32_t> gone;
    const auto rewire = [&](std::uint32_t node) {
        sources.insert(node);
        for (const QueryEdge& e : graph.out(node)) {
            affected.insert(e.node);
        }
    };
    const auto release = [&](const FileRecord& old, const FileRecord* now) {
        analysis::FlatSet<std::uint64_t> keep;
        if (now != nullptr) {
            const auto ids = nodes_of(*now);
            keep.insert(ids.begin(), ids.end());
        }
        for (const auto id : nodes_of(old)) {
            const auto node = graph.dense(id);
            if (!node) {
                throw disagree("'" + old.path + "' names node " + std::to_string(id) +
                               ", which the read model does not hold");
            }
            if (!keep.contains(id)) {
                gone.insert(*node);
                rewire(*node);
            }
        }
    };
    for (const auto& old : gone_records) {
        release(*old, nullptr);
        table.remove_file(old->path);
    }

    // ---- 3. rows and nodes of every changed record
    table.expect_files(static_cast<std::size_t>(std::ranges::count_if(updates, [&](const auto& u) {
        return !before.contains(u.first) && !u.second->record->is_config();
    })));
    for (const auto& [path, update] : updates) {
        const RecordPtr& now = update->record;
        const auto old = before.find(path);
        const auto index = *file_index(path);
        if (old != before.end()) {
            release(*old->second, now.get());
            if (old->second == now || (old->second->extracted == now->extracted &&
                                       old->second->file_node == now->file_node &&
                                       old->second->def_nodes == now->def_nodes)) {
                continue; // only resolution changed: rows and nodes stay
            }
        }
        if (now->is_config()) {
            table.remove_file(path);
            continue;
        }
        const Extracted& ex = *now->extracted;
        const auto defs = ex.summary().defs;
        // One a definition; the decoder holds an entry on disk to it.
        const auto digests = ex.decoded() ? ex.digests().size() : defs;
        if (now->def_nodes.size() != defs || digests != defs || now->file_node == 0) {
            throw disagree("'" + now->path + "' has " + std::to_string(defs) + " defs, " +
                           std::to_string(now->def_nodes.size()) + " nodes and " +
                           std::to_string(digests) + " digests");
        }
        graph.place(now->file_node, {index, kNoIndex});
        const auto first = static_cast<Row>(table.size());
        table.add_file(now->path, ex.surface()); // facts() would keep the file's decoded for good
        for (std::uint32_t d = 0; d < defs; ++d) {
            const Row row = first + d;
            table.pr_score.set(row, change.pagerank ? change.pagerank(now->def_nodes[d]) : 0.0F);
            const auto node = graph.place(now->def_nodes[d], {index, row});
            row_node.push_back(node);
        }
    }

    // ---- 4. file indices moved: re-point every row and node at its record
    const auto first_row = [&](std::string_view path) {
        const auto rows = table.rows_of(path);
        return rows.empty() ? kNoIndex : rows.front();
    };
    if (shifted) {
        file_node.assign(records.size(), kNoIndex);
        file_row.assign(records.size(), kNoIndex);
        for (std::uint32_t i = 0; i < records.size(); ++i) {
            const FileRecord& r = *records[i];
            if (r.is_config()) {
                continue;
            }
            const auto node = graph.dense(r.file_node);
            if (!node) {
                throw disagree("'" + r.path + "' has no file node in the read model");
            }
            file_node[i] = *node;
            file_row[i] = first_row(r.path);
            graph.set_ref(*node, {i, kNoIndex});
            for (const Row row : table.rows_of(r.path)) {
                graph.set_ref(row_node[row], {i, row});
            }
        }
    } else {
        for (const auto& [path, update] : updates) {
            const auto i = *file_index(path);
            file_node[i] =
                update->record->is_config() ? kNoIndex : *graph.dense(update->record->file_node);
            file_row[i] = first_row(path);
        }
    }

    // ---- 5. out-edges of every changed source record: one block for the commit
    BlockWriter out_block;
    const auto out_id = graph.add_block(nullptr);             // placeholder, set below
    std::map<std::uint32_t, std::vector<QueryEdge>> incoming; // new in-edges by target
    for (const auto& [path, update] : updates) {
        const FileRecord& now = *update->record;
        if (now.is_config()) {
            continue;
        }
        std::vector<GraphEdge> edges = update->edges;
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        auto ids = nodes_of(now);
        std::sort(ids.begin(), ids.end());
        std::size_t at = 0;
        for (const auto id : ids) {
            const auto from = *graph.dense(id);
            std::vector<QueryEdge> list;
            for (; at < edges.size() && edges[at].from == id; ++at) {
                const GraphEdge& e = edges[at];
                const auto to = graph.dense(e.to);
                if (!to || gone.contains(*to)) {
                    throw disagree("an edge of '" + now.path + "' ends at node " +
                                   std::to_string(e.to) + ", which no record holds");
                }
                if (e.candidates > std::numeric_limits<std::uint16_t>::max()) {
                    throw disagree("an edge of '" + now.path + "' has " +
                                   std::to_string(e.candidates) + " candidates");
                }
                const auto candidates = static_cast<std::uint16_t>(e.candidates);
                list.push_back({.node = *to,
                                .candidates = candidates,
                                .kind = e.kind,
                                .provenance = e.provenance});
            }
            const auto current = graph.out(from);
            if (std::equal(list.begin(), list.end(), current.begin(), current.end())) {
                continue;
            }
            rewire(from);
            for (const QueryEdge& e : list) {
                affected.insert(e.node);
                incoming[e.node].push_back({.node = from,
                                            .candidates = e.candidates,
                                            .kind = e.kind,
                                            .provenance = e.provenance});
            }
            graph.set_out(from, out_block.add(out_id, list), list);
        }
        if (at != edges.size()) {
            throw disagree("an edge of '" + now.path + "' starts at node " +
                           std::to_string(edges[at].from) + ", which is not one of its nodes");
        }
    }

    // ---- 6. in-edges of every affected target: kept ones from unchanged
    // sources, plus the new ones
    BlockWriter in_block;
    const auto in_id = graph.add_block(nullptr);
    const auto& ids = graph.ids();
    const auto by_source = [&ids](const QueryEdge& a, const QueryEdge& b) {
        return std::make_tuple(ids[a.node], a.kind, a.provenance, a.candidates) <
               std::make_tuple(ids[b.node], b.kind, b.provenance, b.candidates);
    };
    std::vector<std::uint32_t> targets(affected.begin(), affected.end());
    targets.insert(targets.end(), gone.begin(), gone.end());
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    std::vector<QueryEdge> kept;
    std::vector<QueryEdge> dropped;
    std::vector<QueryEdge> merged;
    for (const auto t : targets) {
        // In-lists are sorted by source: the entries of changed sources are a
        // sorted subsequence, the new ones are sorted here, and when the two
        // agree the list is left alone (no new block, no garbage).
        kept.clear();
        dropped.clear();
        for (const QueryEdge& e : graph.in(t)) {
            (sources.contains(e.node) ? dropped : kept).push_back(e);
        }
        std::vector<QueryEdge> added;
        if (const auto it = incoming.find(t); it != incoming.end()) {
            added = std::move(it->second);
            std::sort(added.begin(), added.end(), by_source);
        }
        if (gone.contains(t)) {
            if (!kept.empty() || !added.empty()) {
                throw disagree("node " + std::to_string(graph.id(t)) +
                               " is removed while a file still has an edge to it");
            }
            continue;
        }
        if (added == dropped) {
            continue;
        }
        merged.clear();
        std::merge(kept.begin(), kept.end(), added.begin(), added.end(), std::back_inserter(merged),
                   by_source);
        graph.set_in(t, in_block.add(in_id, merged), merged);
    }
    for (const auto node : gone) {
        graph.remove(node);
    }
    graph.set_block(out_id, out_block.finish());
    graph.set_block(in_id, in_block.finish());

    // ---- 7. PageRank: every row when it was recomputed
    if (change.rescored && change.pagerank) {
        rescore(change.pagerank);
    }
    strings = table.strings().size();
}

void ReadModel::rescore(const std::function<float(std::uint64_t)>& score) {
    for (Row r = 0; r < table.size(); ++r) {
        if (table.live(r)) {
            table.pr_score.set(r, score(node_id(r)));
        }
    }
}

void ReadModel::adopt_records(std::vector<RecordPtr> all) {
    set_records(std::move(all));
    const auto& records = this->records();
    file_row.assign(records.size(), kNoIndex);
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        const auto rows = table.rows_of(records[i]->path);
        if (!rows.empty()) {
            file_row[i] = rows.front();
        }
    }
}

void ReadModel::check() const {
    const auto fail = [](const std::string& problem) {
        throw core::InvariantError("indexer::ReadModel::check", problem,
                                   "rebuild the index (ulsp index --rebuild)");
    };
    const auto& records = this->records();
    const auto rows = table.size();
    if (graph.row_file().size() != rows || row_node.size() != rows ||
        file_node.size() != records.size() || file_row.size() != records.size()) {
        fail("row maps of " + std::to_string(graph.row_file().size()) + " for " +
             std::to_string(rows) + " rows, " + std::to_string(file_node.size()) +
             " file nodes for " + std::to_string(records.size()) + " records");
    }
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        const FileRecord& r = *records[i];
        if (i != 0 && !(records[i - 1]->path < r.path)) {
            fail("records out of order at '" + r.path + "'");
        }
        if (r.is_config()) {
            continue;
        }
        const auto rows_of = table.rows_of(r.path);
        if (file_node[i] >= graph.size() || graph.id(file_node[i]) != r.file_node ||
            rows_of.size() != r.def_nodes.size()) {
            fail("'" + r.path + "' disagrees with the graph or the table");
        }
        for (const Row row : rows_of) {
            if (row_file(row) != i || row_node[row] >= graph.size() ||
                graph.id(row_node[row]) != r.def_nodes.at(row_def(row))) {
                fail("row " + std::to_string(row) + " of '" + r.path +
                     "' disagrees with its record");
            }
        }
    }
    for (std::uint32_t n = 0; n < graph.size(); ++n) {
        const NodeRef ref = graph.ref(n);
        if (graph.live(n) &&
            (ref.file >= records.size() || (ref.row != kNoIndex && ref.row >= rows))) {
            fail("node " + std::to_string(n) + " points outside the records or the table");
        }
    }
}

ReadModel ReadModel::compacted() const {
    analysis::FlatMap<std::uint64_t, float> scores;
    ReadModelChange change;
    change.upserts.reserve(records().size());
    for (const auto& r : records()) {
        change.upserts.push_back({r, r->is_config() ? std::vector<GraphEdge>{} : out_edges(*r)});
    }
    for (Row r = 0; r < table.size(); ++r) {
        if (table.live(r)) {
            scores.emplace(node_id(r), table.pr_score[r]);
        }
    }
    change.pagerank = [&scores](std::uint64_t id) {
        const auto it = scores.find(id);
        return it == scores.end() ? 0.0F : it->second;
    };
    ReadModel fresh;
    fresh.apply(change);
    return fresh;
}

double ReadModel::garbage() const noexcept {
    const auto share = [](std::size_t dead, std::size_t all) {
        return all == 0 ? 0.0 : static_cast<double>(dead) / static_cast<double>(all);
    };
    const double rows = share(table.size() - table.live_count(), table.size());
    const double nodes = share(graph.size() - graph.live_count(), graph.size());
    const double edges =
        share(graph.garbage_edges(), graph.garbage_edges() + 2 * graph.edge_count());
    return std::max({rows, nodes, edges});
}

} // namespace ulsp::indexer
