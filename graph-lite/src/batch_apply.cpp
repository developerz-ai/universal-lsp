// graph_lite_batch_apply: all or nothing, in three steps.
//
//   1. Validate. Walk the operations in order against the graph plus what
//      the batch did so far, touching nothing: fresh ids must be reserved and
//      unused, every other id live at that point. The walk resolves each id
//      once and records the batch's fresh entities and removals as BulkRows.
//   2. Prepare. Everything that can fail: interning, every allocation the
//      commit will need — or, for a bulk build, the whole new base and
//      property store, built aside.
//   3. Commit. Cannot fail: replay into reserved capacity, or adopt the bulk
//      build by moves.
// A refusal in step 1 or 2 leaves the graph exactly as it was.
#include "graph-lite.h"

#include "batch.hpp"
#include "coordination.hpp"
#include "store.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace {

using namespace graph_lite::internal;

constexpr uint64_t kNone = UINT64_MAX;

// Fresh id -> index into the batch's fresh rows. Batches over a reservation
// add consecutive ids, so while they do, the index is arithmetic; the first
// id out of that run switches to a hash map holding every id so far.
class FreshIndex {
public:
    explicit FreshIndex(size_t expected) : expected_(expected) {}

    [[nodiscard]] uint64_t find(graph_lite_id id) const noexcept {
        if (run_)
            return id - first_ < size_ ? id - first_ : kNone;
        const uint64_t* found = map_.find(id);
        return found ? U64Map::value(found) : kNone;
    }

    // `ids` holds every id added so far; id is the next one, not yet in it.
    void add(graph_lite_id id, const std::vector<graph_lite_id>& ids) {
        if (run_ && (size_ == 0 || id == first_ + size_)) {
            if (size_ == 0)
                first_ = id;
            ++size_;
            return;
        }
        if (run_) {
            map_.reserve(expected_);
            for (size_t k = 0; k < ids.size(); ++k)
                map_.insert_reserved(ids[k], k);
            run_ = false;
        }
        map_.insert_reserved(id, ids.size());
    }

private:
    size_t expected_;
    bool run_ = true;
    graph_lite_id first_ = 0;
    uint64_t size_ = 0;
    U64Map map_;
};

class Applier {
public:
    Applier(graph_lite_graph& graph, const graph_lite_batch& batch, Coordination& coord)
        : graph_(graph), store_(graph.store), batch_(batch), coord_(coord) {}

    graph_lite_status validate(uint64_t* error_op) {
        size_t nodes = 0;
        size_t edges = 0;
        for (const BatchOp& op : batch_.ops) {
            nodes += op.type == OpType::add_node;
            edges += op.type == OpType::add_edge;
        }
        fresh_nodes_ = FreshIndex(nodes);
        fresh_edges_ = FreshIndex(edges);
        rows_.node_ids.reserve(nodes);
        rows_.node_tags.reserve(nodes);
        rows_.node_alive.reserve(nodes);
        rows_.edge_ids.reserve(edges);
        rows_.edge_from.reserve(edges);
        rows_.edge_to.reserve(edges);
        rows_.edge_tags.reserve(edges);
        rows_.edge_alive.reserve(edges);
        owner_.assign(batch_.ops.size(), kNone);
        for (size_t i = 0; i < batch_.ops.size(); ++i) {
            const graph_lite_status status = step(batch_.ops[i], owner_[i]);
            if (status != GRAPH_LITE_OK) {
                if (error_op)
                    *error_op = i;
                return status;
            }
        }
        return GRAPH_LITE_OK;
    }

    // Large against the base, or onto an empty graph: build a new base.
    [[nodiscard]] bool bulk() const noexcept {
        const uint64_t fresh = rows_.node_ids.size() + rows_.edge_ids.size();
        return (store_.node_count() == 0 && store_.edge_count() == 0) || fresh > store_.base_size();
    }

    void apply_bulk() {
        BulkBuild built = store_.build_bulk(rows_);
        PropertyStore properties =
            graph_.properties.remapped(built.next.node_remap, built.next.base->node_count(),
                                       built.next.edge_remap, built.next.base->edge_count());
        for (size_t i = 0; i < batch_.ops.size(); ++i) {
            const BatchOp& op = batch_.ops[i];
            if (op.type != OpType::set)
                continue;
            const bool node = op.owner_kind == GRAPH_LITE_NODE;
            const std::vector<uint32_t>& remap =
                node ? built.next.node_remap : built.next.edge_remap;
            const std::vector<uint32_t>& fresh = node ? built.fresh_node : built.fresh_edge;
            const uint32_t owner = owner_[i] < kFreshRef
                                       ? remap[static_cast<uint32_t>(owner_[i])]
                                       : fresh[static_cast<size_t>(owner_[i] - kFreshRef)];
            if (owner == kNoIndex)
                continue; // the owner died later in the batch
            properties.set(op.owner_kind, owner,
                           node ? built.next.base->node_count() : built.next.base->edge_count(),
                           batch_.keys[op.key].c_str(), Cell{op.value_kind, op.value}, text(op));
        }
        IdRanges nodes = remaining(coord_.reserved_nodes, rows_.node_ids);
        IdRanges edges = remaining(coord_.reserved_edges, rows_.edge_ids);
        // Nothing below can throw.
        store_.adopt_bulk(std::move(built.next));
        graph_.properties = std::move(properties);
        commit_reservations(nodes, edges);
    }

    void apply_incremental() {
        std::vector<uint32_t> node_codes(rows_.node_ids.size());
        std::vector<uint32_t> edge_codes(rows_.edge_ids.size());
        for (size_t k = 0; k < node_codes.size(); ++k)
            node_codes[k] = store_.intern_node_tag(rows_.node_tags[k]);
        for (size_t k = 0; k < edge_codes.size(); ++k)
            edge_codes[k] = store_.intern_edge_tag(rows_.edge_tags[k]);
        store_.prepare_slots(rows_.node_ids, rows_.edge_ids);

        // Room for every property write, per (owner kind, key), over the
        // slot counts the commit will reach; string values interned now.
        const std::array<uint32_t, 2> slots{
            static_cast<uint32_t>(store_.node_slots() + rows_.node_ids.size()),
            static_cast<uint32_t>(store_.edge_slots() + rows_.edge_ids.size())};
        std::array<std::vector<uint32_t>, 2> writes{std::vector<uint32_t>(batch_.keys.size(), 0),
                                                    std::vector<uint32_t>(batch_.keys.size(), 0)};
        for (const BatchOp& op : batch_.ops)
            if (op.type == OpType::set)
                ++writes[op.owner_kind][op.key];
        std::array<std::vector<uint32_t>, 2> key_ids{writes[0], writes[1]};
        for (unsigned kind = 0; kind < 2; ++kind)
            for (uint32_t key = 0; key < batch_.keys.size(); ++key)
                if (writes[kind][key] > 0)
                    key_ids[kind][key] = graph_.properties.prepare_key(
                        kind, batch_.keys[key].c_str(), writes[kind][key], slots[kind]);
        std::vector<uint64_t> payload(batch_.ops.size(), 0);
        for (size_t i = 0; i < batch_.ops.size(); ++i) {
            const BatchOp& op = batch_.ops[i];
            if (op.type == OpType::set)
                payload[i] = op.value_kind == GRAPH_LITE_VALUE_STRING
                                 ? graph_.properties.prepare_text(text(op))
                                 : op.value;
        }
        IdRanges nodes = remaining(coord_.reserved_nodes, rows_.node_ids);
        IdRanges edges = remaining(coord_.reserved_edges, rows_.edge_ids);

        // Nothing below can throw: replay in recorded order.
        size_t next_node = 0;
        size_t next_edge = 0;
        for (size_t i = 0; i < batch_.ops.size(); ++i) {
            const BatchOp& op = batch_.ops[i];
            switch (op.type) {
            case OpType::add_node:
                store_.slot_node(op.id, node_codes[next_node++]);
                break;
            case OpType::add_edge: {
                const size_t k = next_edge++;
                store_.slot_edge(op.id, dense_node(rows_.edge_from[k]),
                                 dense_node(rows_.edge_to[k]), edge_codes[k]);
                break;
            }
            case OpType::remove_node:
                (void)store_.node_remove(op.id);
                break;
            case OpType::remove_edge:
                (void)store_.edge_remove(op.id);
                break;
            case OpType::set: {
                const auto kind = static_cast<graph_lite_kind>(op.owner_kind);
                graph_.properties.set_prepared(op.owner_kind, key_ids[op.owner_kind][op.key],
                                               graph_.owner_dense(kind, op.id),
                                               Cell{op.value_kind, payload[i]});
                break;
            }
            }
        }
        commit_reservations(nodes, edges);
    }

private:
    graph_lite_status step(const BatchOp& op, uint64_t& owner) {
        switch (op.type) {
        case OpType::add_node:
            if (!coord_.reserved_nodes.contains(op.id) || fresh_nodes_.find(op.id) != kNone)
                return GRAPH_LITE_ERR_INVALID_ARGUMENT;
            fresh_nodes_.add(op.id, rows_.node_ids);
            rows_.node_ids.push_back(op.id);
            rows_.node_tags.push_back(op.value);
            rows_.node_alive.push_back(1);
            return GRAPH_LITE_OK;
        case OpType::add_edge: {
            if (!coord_.reserved_edges.contains(op.id) || fresh_edges_.find(op.id) != kNone)
                return GRAPH_LITE_ERR_INVALID_ARGUMENT;
            const uint64_t from = node_ref(op.from);
            const uint64_t to = node_ref(op.to);
            if (!node_alive(from) || !node_alive(to))
                return GRAPH_LITE_ERR_NOT_FOUND;
            fresh_edges_.add(op.id, rows_.edge_ids);
            rows_.edge_ids.push_back(op.id);
            rows_.edge_from.push_back(from);
            rows_.edge_to.push_back(to);
            rows_.edge_tags.push_back(op.value);
            rows_.edge_alive.push_back(1);
            return GRAPH_LITE_OK;
        }
        case OpType::remove_node: {
            const uint64_t ref = node_ref(op.id);
            if (!node_alive(ref))
                return GRAPH_LITE_ERR_NOT_FOUND;
            kill(ref, rows_.node_alive, rows_.removed_nodes, store_.node_slots());
            return GRAPH_LITE_OK;
        }
        case OpType::remove_edge: {
            const uint64_t ref = edge_ref(op.id);
            if (!edge_alive(ref))
                return GRAPH_LITE_ERR_NOT_FOUND;
            kill(ref, rows_.edge_alive, rows_.removed_edges, store_.edge_slots());
            return GRAPH_LITE_OK;
        }
        case OpType::set: {
            const bool node = op.owner_kind == GRAPH_LITE_NODE;
            const uint64_t ref = node ? node_ref(op.id) : edge_ref(op.id);
            if (!(node ? node_alive(ref) : edge_alive(ref)))
                return GRAPH_LITE_ERR_NOT_FOUND;
            owner = ref;
            return GRAPH_LITE_OK;
        }
        }
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    }

    // A ref is a live dense slot of the graph (< kFreshRef), a fresh entity
    // (kFreshRef + k), or kNone.
    [[nodiscard]] uint64_t node_ref(graph_lite_id id) const noexcept {
        if (const uint64_t fresh = fresh_nodes_.find(id); fresh != kNone)
            return kFreshRef + fresh;
        const uint32_t dense = store_.node_dense(id);
        return dense == kNoIndex ? kNone : dense;
    }

    [[nodiscard]] uint64_t edge_ref(graph_lite_id id) const noexcept {
        if (const uint64_t fresh = fresh_edges_.find(id); fresh != kNone)
            return kFreshRef + fresh;
        const uint32_t dense = store_.edge_dense(id);
        return dense == kNoIndex ? kNone : dense;
    }

    [[nodiscard]] bool node_alive(uint64_t ref) const noexcept {
        if (ref == kNone)
            return false;
        if (ref >= kFreshRef)
            return rows_.node_alive[static_cast<size_t>(ref - kFreshRef)] != 0;
        return !bit_set(rows_.removed_nodes, static_cast<uint32_t>(ref));
    }

    // An edge dies with either endpoint (the cascade of a node removal).
    [[nodiscard]] bool edge_alive(uint64_t ref) const noexcept {
        if (ref == kNone)
            return false;
        if (ref >= kFreshRef) {
            const auto k = static_cast<size_t>(ref - kFreshRef);
            return rows_.edge_alive[k] != 0 && node_alive(rows_.edge_from[k]) &&
                   node_alive(rows_.edge_to[k]);
        }
        const auto edge = static_cast<uint32_t>(ref);
        return !bit_set(rows_.removed_edges, edge) && node_alive(store_.edge_source(edge)) &&
               node_alive(store_.edge_target(edge));
    }

    static void kill(uint64_t ref, std::vector<uint8_t>& alive, std::vector<uint64_t>& removed,
                     uint32_t slots) {
        if (ref >= kFreshRef) {
            alive[static_cast<size_t>(ref - kFreshRef)] = 0;
            return;
        }
        if (removed.empty())
            removed.assign((static_cast<size_t>(slots) + 63) / 64, 0);
        removed[static_cast<size_t>(ref / 64)] |= uint64_t{1} << (ref % 64);
    }

    // Commit-time endpoint: fresh nodes were slotted earlier in the replay.
    [[nodiscard]] uint32_t dense_node(uint64_t ref) const noexcept {
        if (ref < kFreshRef)
            return static_cast<uint32_t>(ref);
        return store_.node_dense(rows_.node_ids[static_cast<size_t>(ref - kFreshRef)]);
    }

    [[nodiscard]] const char* text(const BatchOp& op) const noexcept {
        return op.value_kind == GRAPH_LITE_VALUE_STRING ? batch_.texts.data() + op.value : nullptr;
    }

    // Reservations left once `used` is consumed. Batches usually add ids in
    // ascending order; only an unordered one pays for a sorted copy.
    static IdRanges remaining(const IdRanges& reserved, const std::vector<graph_lite_id>& used) {
        if (std::is_sorted(used.begin(), used.end()))
            return reserved.without(used);
        std::vector<graph_lite_id> sorted = used;
        std::sort(sorted.begin(), sorted.end());
        return reserved.without(sorted);
    }

    void commit_reservations(IdRanges& nodes, IdRanges& edges) noexcept {
        std::swap(coord_.reserved_nodes, nodes);
        std::swap(coord_.reserved_edges, edges);
    }

    graph_lite_graph& graph_;
    Store& store_;
    const graph_lite_batch& batch_;
    Coordination& coord_;
    BulkRows rows_;
    FreshIndex fresh_nodes_{0};
    FreshIndex fresh_edges_{0};
    std::vector<uint64_t> owner_; // per set op: its owner's ref
};

} // namespace

extern "C" {

graph_lite_status graph_lite_batch_apply(graph_lite_graph* g, const graph_lite_batch* b,
                                         uint64_t* error_op) {
    if (!g || !b)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    if (g->read_only)
        return GRAPH_LITE_ERR_READ_ONLY;
    const WriteScope scope(*g);
    try {
        g->maybe_compact(); // dense indices settle before validation reads them
        Applier applier(*g, *b, *g->coordination);
        const graph_lite_status status = applier.validate(error_op);
        if (status != GRAPH_LITE_OK)
            return status;
        if (applier.bulk())
            applier.apply_bulk();
        else
            applier.apply_incremental();
        return GRAPH_LITE_OK;
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

} // extern "C"
