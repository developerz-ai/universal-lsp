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
#include "fresh_index.hpp"
#include "huge_pages.hpp"
#include "store.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <optional>
#include <utility>
#include <vector>

namespace {

using namespace graph_lite::internal;

class Applier {
public:
    Applier(graph_lite_graph& graph, const graph_lite_batch& batch, Coordination& coord)
        : graph_(graph), store_(graph.store), batch_(batch), coord_(coord) {}

    graph_lite_status validate(uint64_t* error_op) {
        const size_t nodes = batch_.node_adds;
        const size_t edges = batch_.edge_adds;
        const size_t sets = batch_.sets;
        if (nodes > kMaxSlots || edges > kMaxSlots) // a fresh entity is numbered by a u32
            throw CapacityError("graph-lite: batch adds more than the slot limit");
        fresh_nodes_ = FreshIndex(nodes);
        fresh_edges_ = FreshIndex(edges);
        reserve_huge(rows_.node_ids, nodes);
        reserve_huge(rows_.node_tags, nodes);
        reserve_huge(rows_.node_state, nodes);
        reserve_huge(rows_.edge_ids, edges);
        reserve_huge(rows_.edge_from, edges);
        reserve_huge(rows_.edge_to, edges);
        reserve_huge(rows_.edge_tags, edges);
        reserve_huge(rows_.edge_state, edges);
        owners_.reserve(sets);
        for (size_t i = 0; i < batch_.ops.size(); ++i) {
            const graph_lite_status status = step(batch_.ops[i]);
            if (status != GRAPH_LITE_OK) {
                if (error_op)
                    *error_op = i;
                return status;
            }
        }
        // The counts kept while recording are what was reserved: a batch whose
        // counts and operations disagree would grow these where it must not.
        assert(rows_.node_ids.size() == nodes && rows_.edge_ids.size() == edges &&
               owners_.size() == sets && "a batch counts its operations as it records them");
        return GRAPH_LITE_OK;
    }

    // Large against the base, or onto an empty graph: build a new base. So is a
    // batch the overlay has no slots for: a new base counts only survivors.
    [[nodiscard]] bool bulk() const noexcept {
        const uint64_t nodes = rows_.node_ids.size();
        const uint64_t edges = rows_.edge_ids.size();
        return (store_.node_count() == 0 && store_.edge_count() == 0) ||
               nodes + edges > store_.base_size() || store_.node_slots() + nodes > kMaxSlots ||
               store_.edge_slots() + edges > kMaxSlots;
    }

    void apply_bulk() {
        std::optional<IdRanges> nodes = remaining(coord_.reserved_nodes, rows_.node_ids);
        std::optional<IdRanges> edges = remaining(coord_.reserved_edges, rows_.edge_ids);
        BulkBuild built = store_.build_bulk(std::move(rows_));
        // Properties are rebuilt aside, on a copy: owners the batch removes
        // drop their cells (strings released), survivors move to their new
        // slots, then the batch's writes land. All fallible, none visible.
        PropertyStore properties = graph_.properties;
        for (uint32_t node = 0; node < store_.node_slots(); ++node)
            if (store_.node_live(node) && built.next.node_remap[node] == kNoIndex)
                properties.erase_owner(GRAPH_LITE_NODE, node);
        for (uint32_t edge = 0; edge < store_.edge_slots(); ++edge)
            if (store_.edge_live(edge) && built.next.edge_remap[edge] == kNoIndex)
                properties.erase_owner(GRAPH_LITE_EDGE, edge);
        properties.adopt(properties.remapped(built.next.node_remap, built.next.base->node_count(),
                                             built.next.edge_remap, built.next.base->edge_count()));
        // A batch that writes no property is not read again to learn that.
        for (size_t i = 0, set = 0; set < owners_.size(); ++i) {
            const BatchOp& op = batch_.ops[i];
            if (op.type != OpType::set)
                continue;
            const Ref ref = owners_[set++];
            const bool node = op.owner_kind == GRAPH_LITE_NODE;
            const std::vector<uint32_t>& remap =
                node ? built.next.node_remap : built.next.edge_remap;
            const std::vector<uint32_t>& fresh = node ? built.fresh_node : built.fresh_edge;
            uint32_t owner = ref.index; // a fresh entity no array moved
            if (!ref.fresh || !fresh.empty())
                owner = (ref.fresh ? fresh : remap)[ref.index];
            if (owner == kNoIndex)
                continue; // the owner died later in the batch
            properties.set(op.owner_kind, owner,
                           node ? built.next.base->node_count() : built.next.base->edge_count(),
                           batch_.keys[op.key].c_str(), Cell{op.value_kind, op.value}, text(op));
        }
        // Nothing below can throw.
        store_.adopt_bulk(std::move(built.next));
        graph_.properties = std::move(properties);
        commit_reservations(nodes, edges);
    }

    void apply_incremental() {
        first_fresh_node_ = store_.node_slots(); // before any fresh one is slotted
        std::vector<uint32_t> node_codes(rows_.node_ids.size());
        std::vector<uint32_t> edge_codes(rows_.edge_ids.size());
        for (size_t k = 0; k < node_codes.size(); ++k)
            node_codes[k] = store_.intern_node_tag(rows_.node_tags[k]);
        for (size_t k = 0; k < edge_codes.size(); ++k)
            edge_codes[k] = store_.intern_edge_tag(rows_.edge_tags[k]);
        store_.prepare_slots(rows_.node_ids, rows_.edge_ids, touched());

        // Room for every property write, per (owner kind, key), over the
        // slot counts the commit will reach; string values acquired now and
        // released again if anything below refuses.
        const std::array<uint32_t, 2> slots{
            static_cast<uint32_t>(store_.node_slots() + rows_.node_ids.size()),
            static_cast<uint32_t>(store_.edge_slots() + rows_.edge_ids.size())};
        const std::array<std::vector<uint64_t>, 2> owners = distinct_owners();
        std::array<std::vector<uint32_t>, 2> key_ids{
            std::vector<uint32_t>(batch_.keys.size(), kNoIndex),
            std::vector<uint32_t>(batch_.keys.size(), kNoIndex)};
        for (unsigned kind = 0; kind < 2; ++kind)
            for (size_t key = 0; key < batch_.keys.size(); ++key)
                if (owners[kind][key] > 0)
                    key_ids[kind][key] = graph_.properties.prepare_key(
                        kind, batch_.keys[key].c_str(), owners[kind][key], slots[kind]);
        TextRefs texts(graph_.properties, string_writes());
        std::vector<uint64_t> payload(batch_.ops.size(), 0);
        for (size_t i = 0; i < batch_.ops.size(); ++i) {
            const BatchOp& op = batch_.ops[i];
            if (op.type == OpType::set)
                payload[i] =
                    op.value_kind == GRAPH_LITE_VALUE_STRING ? texts.acquire(text(op)) : op.value;
        }
        std::optional<IdRanges> nodes = remaining(coord_.reserved_nodes, rows_.node_ids);
        std::optional<IdRanges> edges = remaining(coord_.reserved_edges, rows_.edge_ids);

        // Nothing below can throw: replay in recorded order.
        texts.commit(); // each acquired reference now belongs to its cell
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
                store_.slot_edge(op.id, from_at_commit(k), to_at_commit(k), edge_codes[k]);
                break;
            }
            case OpType::remove_node:
                remove_node(store_.node_dense(op.id));
                break;
            case OpType::remove_edge: {
                const uint32_t edge = store_.edge_dense(op.id);
                graph_.properties.erase_owner(GRAPH_LITE_EDGE, edge);
                store_.commit_edge_remove(edge);
                break;
            }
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
    // String references taken for a batch's writes: released on unwind,
    // handed to the cells once the replay is certain to run.
    class TextRefs {
    public:
        // Room for `count` references up front: one reservation, not one per
        // write (growing by one copies every handle each time).
        TextRefs(PropertyStore& properties, size_t count) : properties_(properties) {
            held_.reserve(count);
        }

        ~TextRefs() {
            for (const uint64_t handle : held_)
                properties_.release_text(handle);
        }

        TextRefs(const TextRefs&) = delete;
        TextRefs& operator=(const TextRefs&) = delete;

        uint64_t acquire(const char* text) {
            assert(held_.size() < held_.capacity() && "constructed with the write count");
            const uint64_t handle = properties_.acquire_text(text);
            held_.push_back(handle); // reserved: cannot throw
            return handle;
        }

        void commit() noexcept { held_.clear(); }

    private:
        PropertyStore& properties_;
        std::vector<uint64_t> held_;
    };

    [[nodiscard]] size_t string_writes() const noexcept {
        return static_cast<size_t>(
            std::count_if(batch_.ops.begin(), batch_.ops.end(), [](const BatchOp& op) {
                return op.type == OpType::set && op.value_kind == GRAPH_LITE_VALUE_STRING;
            }));
    }

    // Per owner kind and key, how many distinct owners the batch writes: what
    // a column must make room for. Rewrites of one owner need one cell, and
    // counting them as many would tip a sparse column dense for nothing.
    [[nodiscard]] std::array<std::vector<uint64_t>, 2> distinct_owners() const {
        std::array<std::vector<std::pair<uint32_t, uint64_t>>, 2> pairs; // (key, owner)
        for (size_t i = 0, set = 0; i < batch_.ops.size(); ++i)
            if (batch_.ops[i].type == OpType::set)
                pairs[batch_.ops[i].owner_kind].emplace_back(batch_.ops[i].key,
                                                             owners_[set++].packed());
        std::array<std::vector<uint64_t>, 2> owners{std::vector<uint64_t>(batch_.keys.size(), 0),
                                                    std::vector<uint64_t>(batch_.keys.size(), 0)};
        for (unsigned kind = 0; kind < 2; ++kind) {
            std::sort(pairs[kind].begin(), pairs[kind].end());
            const auto end = std::unique(pairs[kind].begin(), pairs[kind].end());
            for (auto it = pairs[kind].begin(); it != end; ++it)
                ++owners[kind][it->first];
        }
        return owners;
    }

    // Dense nodes whose degree records the replay adjusts (Delta::prepare_batch):
    // endpoints of fresh edges, of removed edges, and removed nodes with their
    // neighbours. Empty when every node already has a record.
    [[nodiscard]] std::vector<uint32_t> touched() const {
        std::vector<uint32_t> nodes;
        if (store_.delta().dense())
            return nodes;
        for (size_t k = 0; k < rows_.edge_ids.size(); ++k) {
            nodes.push_back(from_at_commit(k));
            nodes.push_back(to_at_commit(k));
        }
        const auto gather = [&nodes](uint32_t neighbor, uint32_t) { nodes.push_back(neighbor); };
        for (const BatchOp& op : batch_.ops) {
            if (op.type == OpType::remove_edge) {
                const uint32_t edge = store_.edge_dense(op.id); // kNoIndex: a fresh edge
                if (edge != kNoIndex) {
                    nodes.push_back(store_.edge_from(edge));
                    nodes.push_back(store_.edge_to(edge));
                }
            } else if (op.type == OpType::remove_node) {
                const uint32_t node = store_.node_dense(op.id); // kNoIndex: a fresh node
                if (node != kNoIndex) {
                    nodes.push_back(node);
                    store_.for_each_adjacent<true>(node, gather);
                    store_.for_each_adjacent<false>(node, gather);
                }
            }
        }
        std::sort(nodes.begin(), nodes.end());
        nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
        return nodes;
    }

    // A node removal at replay: the properties of the node and of every
    // incident edge go first (strings freed), then the store tombstones the
    // lot. Records were prepared; nothing allocates.
    void remove_node(uint32_t node) noexcept {
        const auto drop = [this](uint32_t, uint32_t edge) noexcept {
            graph_.properties.erase_owner(GRAPH_LITE_EDGE, edge);
        };
        if (graph_.properties.any(GRAPH_LITE_EDGE)) {
            store_.for_each_adjacent<true>(node, drop);
            store_.for_each_adjacent<false>(node, drop);
        }
        graph_.properties.erase_owner(GRAPH_LITE_NODE, node);
        store_.commit_node_remove(node);
    }

    graph_lite_status step(const BatchOp& op) {
        switch (op.type) {
        case OpType::add_node:
            if (!coord_.reserved_nodes.contains(op.id) || fresh_nodes_.find(op.id) != kNone)
                return GRAPH_LITE_ERR_INVALID_ARGUMENT;
            fresh_nodes_.add(op.id, rows_.node_ids);
            rows_.node_ids.push_back(op.id);
            rows_.node_tags.push_back(op.value);
            rows_.node_state.push_back(kAlive);
            return GRAPH_LITE_OK;
        case OpType::add_edge: {
            if (!coord_.reserved_edges.contains(op.id) || fresh_edges_.find(op.id) != kNone)
                return GRAPH_LITE_ERR_INVALID_ARGUMENT;
            const Ref from = node_ref(op.from);
            const Ref to = node_ref(op.to);
            if (!node_alive(from) || !node_alive(to))
                return GRAPH_LITE_ERR_NOT_FOUND;
            fresh_edges_.add(op.id, rows_.edge_ids);
            rows_.edge_ids.push_back(op.id);
            rows_.edge_from.push_back(from.index);
            rows_.edge_to.push_back(to.index);
            rows_.edge_tags.push_back(op.value);
            rows_.edge_state.push_back(static_cast<uint8_t>(kAlive | (from.fresh ? kFromFresh : 0) |
                                                            (to.fresh ? kToFresh : 0)));
            return GRAPH_LITE_OK;
        }
        case OpType::remove_node: {
            const Ref ref = node_ref(op.id);
            if (!node_alive(ref))
                return GRAPH_LITE_ERR_NOT_FOUND;
            kill(ref, rows_.node_state, rows_.removed_nodes, store_.node_slots());
            return GRAPH_LITE_OK;
        }
        case OpType::remove_edge: {
            const Ref ref = edge_ref(op.id);
            if (!edge_alive(ref))
                return GRAPH_LITE_ERR_NOT_FOUND;
            kill(ref, rows_.edge_state, rows_.removed_edges, store_.edge_slots());
            return GRAPH_LITE_OK;
        }
        case OpType::set: {
            const bool node = op.owner_kind == GRAPH_LITE_NODE;
            const Ref ref = node ? node_ref(op.id) : edge_ref(op.id);
            if (!(node ? node_alive(ref) : edge_alive(ref)))
                return GRAPH_LITE_ERR_NOT_FOUND;
            owners_.push_back(ref); // reserved: cannot throw
            return GRAPH_LITE_OK;
        }
        }
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    }

    // An entity an operation names: a live slot of the graph, or the batch's
    // index-th fresh one. Kept apart rather than numbered on from the graph's
    // slots, so the two together may pass what a u32 counts.
    struct Ref {
        uint32_t index;
        bool fresh;

        [[nodiscard]] uint64_t packed() const noexcept { return uint64_t{index} * 2 + fresh; }
    };

    // index kNoIndex, not fresh: no such entity.
    [[nodiscard]] Ref node_ref(graph_lite_id id) const noexcept {
        if (const uint64_t fresh = fresh_nodes_.find(id); fresh != kNone)
            return {static_cast<uint32_t>(fresh), true};
        return {store_.node_dense(id), false};
    }

    [[nodiscard]] Ref edge_ref(graph_lite_id id) const noexcept {
        if (const uint64_t fresh = fresh_edges_.find(id); fresh != kNone)
            return {static_cast<uint32_t>(fresh), true};
        return {store_.edge_dense(id), false};
    }

    [[nodiscard]] Ref from_of(uint32_t k) const noexcept {
        return {rows_.edge_from[k], (rows_.edge_state[k] & kFromFresh) != 0};
    }

    [[nodiscard]] Ref to_of(uint32_t k) const noexcept {
        return {rows_.edge_to[k], (rows_.edge_state[k] & kToFresh) != 0};
    }

    // Endpoints of fresh edge k as the replay slots them: fresh nodes follow the
    // graph's slots in recorded order, so k-th added is k-th slotted.
    [[nodiscard]] uint32_t from_at_commit(size_t k) const noexcept {
        const Ref ref = from_of(static_cast<uint32_t>(k));
        return ref.fresh ? first_fresh_node_ + ref.index : ref.index;
    }

    [[nodiscard]] uint32_t to_at_commit(size_t k) const noexcept {
        const Ref ref = to_of(static_cast<uint32_t>(k));
        return ref.fresh ? first_fresh_node_ + ref.index : ref.index;
    }

    [[nodiscard]] bool node_alive(Ref ref) const noexcept {
        if (ref.fresh)
            return (rows_.node_state[ref.index] & kAlive) != 0;
        return ref.index != kNoIndex && !bit_set(rows_.removed_nodes, ref.index);
    }

    // An edge dies with either endpoint (the cascade of a node removal).
    [[nodiscard]] bool edge_alive(Ref ref) const noexcept {
        if (ref.fresh)
            return (rows_.edge_state[ref.index] & kAlive) != 0 && node_alive(from_of(ref.index)) &&
                   node_alive(to_of(ref.index));
        return ref.index != kNoIndex && !bit_set(rows_.removed_edges, ref.index) &&
               node_alive({store_.edge_from(ref.index), false}) &&
               node_alive({store_.edge_to(ref.index), false});
    }

    static void kill(Ref ref, std::vector<uint8_t>& state, std::vector<uint64_t>& removed,
                     uint32_t slots) {
        if (ref.fresh) {
            state[ref.index] = static_cast<uint8_t>(state[ref.index] & ~kAlive);
            return;
        }
        if (removed.empty())
            removed.assign((static_cast<size_t>(slots) + 63) / 64, 0);
        removed[ref.index / 64] |= uint64_t{1} << (ref.index % 64);
    }

    [[nodiscard]] const char* text(const BatchOp& op) const noexcept {
        return op.value_kind == GRAPH_LITE_VALUE_STRING ? batch_.texts.data() + op.value : nullptr;
    }

    // Reservations left once `used` is consumed; nullopt when nothing is, so
    // a batch that adds nothing never copies the ranges. Batches usually add
    // ids in ascending order; only an unordered one pays for a sorted copy.
    static std::optional<IdRanges> remaining(const IdRanges& reserved,
                                             const std::vector<graph_lite_id>& used) {
        if (used.empty())
            return std::nullopt;
        if (std::is_sorted(used.begin(), used.end()))
            return reserved.without(used);
        std::vector<graph_lite_id> sorted = used;
        std::sort(sorted.begin(), sorted.end());
        return reserved.without(sorted);
    }

    void commit_reservations(std::optional<IdRanges>& nodes,
                             std::optional<IdRanges>& edges) noexcept {
        if (nodes)
            std::swap(coord_.reserved_nodes, *nodes);
        if (edges)
            std::swap(coord_.reserved_edges, *edges);
    }

    graph_lite_graph& graph_;
    Store& store_;
    const graph_lite_batch& batch_;
    Coordination& coord_;
    BulkRows rows_;
    FreshIndex fresh_nodes_{0};
    FreshIndex fresh_edges_{0};
    std::vector<Ref> owners_; // per set op, in op order
    uint32_t first_fresh_node_ = 0;
};

} // namespace

extern "C" {

graph_lite_status graph_lite_batch_apply(graph_lite_graph* g, const graph_lite_batch* b,
                                         uint64_t* error_op) {
    if (!g || !b)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    if (g->read_only)
        return GRAPH_LITE_ERR_READ_ONLY;
    try {
        const WriteScope scope(*g);
        g->maintain(); // dense indices settle before validation reads them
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
