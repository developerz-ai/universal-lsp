// Random operations through the C ABI, each made on the library and on a
// shadow_graph.hpp beside it, and their answers compared: status, issued id, the
// operation a batch was refused at, and everything a graph answers afterwards.
// Bytes decide the operations, so a seed and a fuzzer drive the same code
// (op_sequence_test.cpp, op_sequence_alloc_test.cpp, fuzz/fuzz_ops.cpp).
//
// No test framework here: a difference is a Mismatch, thrown.
#pragma once

#include "graph-lite.h"

#include "op_reads.hpp"
#include "shadow_graph.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace graph_lite_test {

struct GraphRelease {
    void operator()(graph_lite_graph* g) const { graph_lite_graph_destroy(g); }
};

struct BatchRelease {
    void operator()(graph_lite_batch* b) const { graph_lite_batch_destroy(b); }
};

using Graph = std::unique_ptr<graph_lite_graph, GraphRelease>;
using Batch = std::unique_ptr<graph_lite_batch, BatchRelease>;

// One write, as a batch records it. Made on a Shadow it says what the library
// must answer.
struct ShadowOp {
    enum class Kind : uint8_t { add_node, add_edge, remove_node, remove_edge, set };

    Kind kind = Kind::add_node;
    graph_lite_id id = 0;
    graph_lite_id from = 0;
    graph_lite_id to = 0;
    graph_lite_tag tag = 0;
    graph_lite_kind owner = GRAPH_LITE_NODE;
    std::string key{};
    ShadowValue value{};

    graph_lite_status apply(Shadow& shadow) const {
        switch (kind) {
        case Kind::add_node:
            if (!shadow.reserved_nodes.contains(id))
                return GRAPH_LITE_ERR_INVALID_ARGUMENT;
            shadow.reserved_nodes.use(id);
            shadow.nodes[id].tag = tag;
            return GRAPH_LITE_OK;
        case Kind::add_edge:
            if (!shadow.reserved_edges.contains(id))
                return GRAPH_LITE_ERR_INVALID_ARGUMENT;
            if (!shadow.nodes.contains(from) || !shadow.nodes.contains(to))
                return GRAPH_LITE_ERR_NOT_FOUND;
            shadow.reserved_edges.use(id);
            shadow.edges[id] = Shadow::Edge{from, to, tag, {}};
            return GRAPH_LITE_OK;
        case Kind::remove_node:
            if (!shadow.nodes.contains(id))
                return GRAPH_LITE_ERR_NOT_FOUND;
            shadow.remove_node(id);
            return GRAPH_LITE_OK;
        case Kind::remove_edge:
            return shadow.edges.erase(id) == 1 ? GRAPH_LITE_OK : GRAPH_LITE_ERR_NOT_FOUND;
        case Kind::set: {
            ShadowProperties* const properties = shadow.properties(owner, id);
            if (properties == nullptr)
                return GRAPH_LITE_ERR_NOT_FOUND;
            (*properties)[key] = value;
            return GRAPH_LITE_OK;
        }
        }
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    }

    graph_lite_status record(graph_lite_batch* batch) const {
        switch (kind) {
        case Kind::add_node:
            return graph_lite_batch_add_node(batch, id, tag);
        case Kind::add_edge:
            return graph_lite_batch_add_edge(batch, id, from, to, tag);
        case Kind::remove_node:
            return graph_lite_batch_remove_node(batch, id);
        case Kind::remove_edge:
            return graph_lite_batch_remove_edge(batch, id);
        case Kind::set:
            break;
        }
        const char* const name = key.c_str();
        if (const auto* integer = std::get_if<int64_t>(&value))
            return graph_lite_batch_set_int(batch, owner, id, name, *integer);
        if (const auto* real = std::get_if<double>(&value))
            return graph_lite_batch_set_double(batch, owner, id, name, *real);
        if (const auto* flag = std::get_if<bool>(&value))
            return graph_lite_batch_set_bool(batch, owner, id, name, *flag ? 7 : 0);
        return graph_lite_batch_set_string(batch, owner, id, name,
                                           std::get<std::string>(value).c_str());
    }

    // The same write as a call of its own. Adds name no id: the graph does.
    graph_lite_status call(graph_lite_graph* g, graph_lite_id* issued) const {
        switch (kind) {
        case Kind::add_node:
            return graph_lite_add_node(g, tag, issued);
        case Kind::add_edge:
            return graph_lite_add_edge(g, from, to, tag, issued);
        case Kind::remove_node:
            return graph_lite_remove_node(g, id);
        case Kind::remove_edge:
            return graph_lite_remove_edge(g, id);
        case Kind::set:
            break;
        }
        const char* const name = key.c_str();
        if (const auto* integer = std::get_if<int64_t>(&value))
            return graph_lite_set_int(g, owner, id, name, *integer);
        if (const auto* real = std::get_if<double>(&value))
            return graph_lite_set_double(g, owner, id, name, *real);
        if (const auto* flag = std::get_if<bool>(&value))
            return graph_lite_set_bool(g, owner, id, name, *flag ? 7 : 0);
        return graph_lite_set_string(g, owner, id, name, std::get<std::string>(value).c_str());
    }
};

// Makes a call once. A test that refuses allocations has its own: it makes the
// call again and again, and calls `unchanged` after each refusal.
struct Once {
    template <typename Call, typename Unchanged>
    graph_lite_status operator()(Call&& call, Unchanged&&) {
        return call();
    }

    // Called wherever the graph is compared: a test that links the library's
    // internals looks at what no answer shows.
    void settled(const graph_lite_graph*, const Shadow&) const {}
};

// Compacts as graph_lite_compact does, in one call. On one thread no write comes
// between the build and the hand-over, so the next one has nothing to fold in:
// coordination_test.cpp has a compactor that does it in two halves.
struct AtOnce {
    graph_lite_status operator()(graph_lite_graph* g) { return graph_lite_compact(g); }
};

struct Frozen {
    Graph graph;
    std::string answers;
};

// A sequence saves to one path again and again. Windows takes a free name only.
#ifdef _WIN32
inline constexpr bool kReplacesFiles = false;
#else
inline constexpr bool kReplacesFiles = true;
#endif

// The keys a sequence writes, and everything a graph of one answers.
inline const std::vector<std::string> kKeys{"a", "", "b", "a key too long for a small string"};

inline std::string dump_sequence(const graph_lite_graph* g) {
    return dump(g, kKeys);
}

template <typename Attempt = Once, typename Compactor = AtOnce>
class OpSequence {
public:
    // Every `check_every`th operation the whole graph is compared; `path`, when
    // not empty, is a file the sequence may save to and load from.
    OpSequence(Choices choices, unsigned check_every, std::string path = {}, Attempt attempt = {},
               Compactor compactor = {})
        : choices_(choices), check_every_(check_every), path_(std::move(path)),
          attempt_(std::move(attempt)), compactor_(std::move(compactor)) {
        graph_lite_graph* raw = nullptr;
        expect(attempt_([&raw] { return graph_lite_graph_create(&raw); },
                        [&raw] { agree(raw == nullptr, "a refused create published a graph"); }),
               GRAPH_LITE_OK, "create");
        graph_.reset(raw);
    }

    void run() {
        for (unsigned made = 1; !choices_.done(); ++made) {
            step();
            if (made % check_every_ == 0)
                compare("the graph after an operation");
        }
        compare("the graph at the end");
        for (Frozen& frozen : frozen_)
            thaw(frozen);
    }

    // Snapshots still held, each with what it must answer, for other threads.
    [[nodiscard]] std::vector<Frozen> take_snapshots() { return std::exchange(frozen_, {}); }

    [[nodiscard]] bool done() const { return choices_.done(); }

    void step() {
        const uint8_t choice = choices_.byte();
        if (choice < 60)
            write(add_node());
        else if (choice < 130)
            write(add_edge());
        else if (choice < 142)
            write(remove(ShadowOp::Kind::remove_node));
        else if (choice < 156)
            write(remove(ShadowOp::Kind::remove_edge));
        else if (choice < 192)
            write(set());
        else if (choice < 200)
            remove_property();
        else if (choice < 210)
            reserve();
        else if (choice < 224)
            batch();
        else if (choice < 232)
            snapshot_or_release();
        else if (choice < 238)
            compact();
        else if (choice < 240)
            reload();
        else
            read_random(graph_.get(), choices_, attempt_);
    }

    void snapshot() {
        graph_lite_graph* raw = nullptr;
        expect(make("a refused snapshot", [&] { return graph_lite_snapshot(graph_.get(), &raw); }),
               GRAPH_LITE_OK, "snapshot");
        Frozen frozen{Graph(raw), dump(shadow_, kKeys)};
        graph_lite_id id = 0;
        expect(graph_lite_add_node(raw, 1, &id), GRAPH_LITE_ERR_READ_ONLY, "a snapshot's add");
        thaw(frozen); // as it is now, and again when it goes
        frozen_.push_back(std::move(frozen));
    }

    // A graph read back is the graph, and its counters go on where they were.
    // Reservations are not saved.
    void reload() {
        if (path_.empty())
            return;
        expect(make("a refused save",
                    [&] { return graph_lite_save(graph_.get(), path_.c_str(), nullptr); }),
               GRAPH_LITE_OK, "save");
        graph_lite_graph* raw = nullptr;
        expect(attempt_([&] { return graph_lite_load(path_.c_str(), &raw, nullptr); },
                        [&raw] { agree(raw == nullptr, "a refused load published a graph"); }),
               GRAPH_LITE_OK, "load");
        graph_.reset(raw);
        shadow_.reserved_nodes = {};
        shadow_.reserved_edges = {};
        compare("the graph read back");
    }

private:
    void compare(const char* what) const {
        agree(dump_sequence(graph_.get()) == dump(shadow_, kKeys), what);
        attempt_.settled(graph_.get(), shadow_);
    }

    // A call that may be refused memory, and then must have changed nothing.
    template <typename Call>
    graph_lite_status make(const char* what, Call&& call) {
        std::optional<std::string> before; // rendered when a refusal asks for it
        return attempt_(call, [&] {
            if (!before)
                before = dump(shadow_, kKeys);
            agree(dump_sequence(graph_.get()) == *before, what);
            attempt_.settled(graph_.get(), shadow_);
        });
    }

    // Mostly a live id; else one never issued, gone, reserved or 0.
    template <typename Live>
    graph_lite_id pick(const Live& live, graph_lite_id next) {
        if (live.empty() || choices_.one_in(12))
            return choices_.below(static_cast<uint32_t>(std::min<uint64_t>(next, 5000)) + 2);
        return std::next(live.begin(), static_cast<std::ptrdiff_t>(choices_.below(live.size())))
            ->first;
    }

    graph_lite_id node() { return pick(shadow_.nodes, shadow_.next_node); }

    graph_lite_id edge() { return pick(shadow_.edges, shadow_.next_edge); }

    ShadowOp add_node() { return {.kind = ShadowOp::Kind::add_node, .tag = choices_.tag()}; }

    ShadowOp add_edge() {
        ShadowOp op{.kind = ShadowOp::Kind::add_edge};
        op.from = node();
        op.to = node();
        op.tag = choices_.tag();
        return op;
    }

    ShadowOp remove(ShadowOp::Kind kind) {
        return {.kind = kind, .id = kind == ShadowOp::Kind::remove_node ? node() : edge()};
    }

    ShadowOp set() {
        ShadowOp op{.kind = ShadowOp::Kind::set};
        op.owner = choices_.one_in(3) ? GRAPH_LITE_EDGE : GRAPH_LITE_NODE;
        op.id = op.owner == GRAPH_LITE_NODE ? node() : edge();
        op.key = kKeys[choices_.below(kKeys.size())];
        const uint32_t many = choices_.below(1000);
        switch (choices_.below(5)) {
        case 0:
            op.value = static_cast<int64_t>(many) - 500;
            break;
        case 1:
            op.value = static_cast<double>(many) / 8;
            break;
        case 2:
            op.value = many % 2 == 0;
            break;
        case 3:
            op.value = "text " + std::to_string(many % 7);
            break; // shared by many
        default:
            op.value = std::string(many, static_cast<char>('a' + many % 26));
            break;
        }
        return op;
    }

    // One call. An add issues the next id, which the shadow then reserves and uses.
    void write(ShadowOp op) {
        graph_lite_id issued = 0;
        const graph_lite_status status =
            make("a refused write", [&] { return op.call(graph_.get(), &issued); });
        const bool node = op.kind == ShadowOp::Kind::add_node;
        if (node || op.kind == ShadowOp::Kind::add_edge) {
            graph_lite_id& next = node ? shadow_.next_node : shadow_.next_edge;
            ShadowReservations& reserved = node ? shadow_.reserved_nodes : shadow_.reserved_edges;
            op.id = next;
            reserved.add(next, 1);
            const graph_lite_status want = op.apply(shadow_);
            expect(status, want, "add");
            agree(issued == (want == GRAPH_LITE_OK ? op.id : 0), "the id an add issued");
            if (want == GRAPH_LITE_OK)
                ++next;
            else
                reserved.use(op.id); // it is the next add's
            return;
        }
        expect(status, op.apply(shadow_), "write");
    }

    void remove_property() {
        const graph_lite_kind owner = choices_.one_in(3) ? GRAPH_LITE_EDGE : GRAPH_LITE_NODE;
        const graph_lite_id id = owner == GRAPH_LITE_NODE ? node() : edge();
        const std::string& key = kKeys[choices_.below(kKeys.size())];
        const graph_lite_status status = make("a refused removal of a property", [&] {
            return graph_lite_remove_property(graph_.get(), owner, id, key.c_str());
        });
        ShadowProperties* const properties = shadow_.properties(owner, id);
        const bool had = properties != nullptr && properties->erase(key) == 1;
        expect(status, had ? GRAPH_LITE_OK : GRAPH_LITE_ERR_NOT_FOUND, "remove_property");
    }

    void reserve() {
        const bool nodes = choices_.one_in(2);
        // Now and then so many that the ids after them are far away.
        const uint64_t count =
            choices_.one_in(16) ? uint64_t{1} << (12 + choices_.below(29)) : 1 + choices_.below(24);
        graph_lite_id first = 0;
        const auto call = nodes ? graph_lite_reserve_node_ids : graph_lite_reserve_edge_ids;
        expect(make("a refused reservation", [&] { return call(graph_.get(), count, &first); }),
               GRAPH_LITE_OK, "reserve");
        graph_lite_id& next = nodes ? shadow_.next_node : shadow_.next_edge;
        agree(first == next, "the first reserved id");
        (nodes ? shadow_.reserved_nodes : shadow_.reserved_edges).add(first, count);
        next += count;
    }

    // An id of a reservation, in no order; now and then one that is none.
    graph_lite_id fresh(const ShadowReservations& reserved) {
        if (reserved.ranges().empty() || choices_.one_in(40))
            return 1 + choices_.below(64);
        const auto range =
            std::next(reserved.ranges().begin(),
                      static_cast<std::ptrdiff_t>(choices_.below(reserved.ranges().size())));
        const uint64_t left = range->second - range->first;
        return choices_.one_in(30) ? range->second - 1
                                   : range->first + choices_.below(std::min<uint64_t>(left, 6));
    }

    void batch() {
        graph_lite_batch* raw = nullptr;
        expect(attempt_([&raw] { return graph_lite_batch_create(&raw); }, [] {}), GRAPH_LITE_OK,
               "batch_create");
        const Batch recorded(raw);
        std::vector<ShadowOp> ops;
        // What the batch reaches so far, to name entities it added itself.
        std::swap(shadow_, scratch_);
        shadow_ = scratch_;
        const size_t count = choices_.below(choices_.one_in(6) ? 400 : 24);
        for (size_t k = 0; k < count && !choices_.done(); ++k) {
            ShadowOp op;
            const uint32_t kind = choices_.below(20);
            if (kind < 6) {
                op = add_node();
                op.id = fresh(shadow_.reserved_nodes);
            } else if (kind < 13) {
                op = add_edge();
                op.id = fresh(shadow_.reserved_edges);
                op.from = std::max<graph_lite_id>(op.from, 1); // 0 is refused as it is recorded
                op.to = std::max<graph_lite_id>(op.to, 1);
            } else if (kind < 15) {
                op = remove(kind == 13 ? ShadowOp::Kind::remove_node : ShadowOp::Kind::remove_edge);
            } else {
                op = set();
            }
            op.id = std::max<graph_lite_id>(op.id, 1);
            // Most batches are good: an operation that would refuse one is
            // seldom kept.
            Shadow next = shadow_;
            if (op.apply(next) == GRAPH_LITE_OK)
                shadow_ = std::move(next);
            else if (!choices_.one_in(25))
                continue;
            expect(attempt_([&] { return op.record(recorded.get()); },
                            [&] {
                                agree(graph_lite_batch_size(recorded.get()) == ops.size(),
                                      "a refused record grew the batch");
                            }),
                   GRAPH_LITE_OK, "record");
            ops.push_back(std::move(op));
        }
        std::swap(shadow_, scratch_);
        agree(graph_lite_batch_size(recorded.get()) == ops.size(), "batch_size");
        apply(recorded.get(), ops);
        if (choices_.one_in(4)) // it can be applied again, but its adds are used
            apply(recorded.get(), ops);
    }

    void apply(const graph_lite_batch* recorded, const std::vector<ShadowOp>& ops) {
        constexpr uint64_t kUntouched = UINT64_MAX;
        Shadow after = shadow_;
        graph_lite_status want = GRAPH_LITE_OK;
        uint64_t want_at = kUntouched;
        for (size_t k = 0; k < ops.size() && want == GRAPH_LITE_OK; ++k)
            if (want = ops[k].apply(after); want != GRAPH_LITE_OK)
                want_at = k;
        uint64_t at = kUntouched;
        expect(make("a batch refused memory",
                    [&] { return graph_lite_batch_apply(graph_.get(), recorded, &at); }),
               want, "batch_apply");
        agree(at == want_at, "the operation a batch was refused at");
        if (want == GRAPH_LITE_OK)
            shadow_ = std::move(after);
        compare("the graph after a batch");
    }

    void snapshot_or_release() {
        if (frozen_.empty() || (frozen_.size() < 6 && !choices_.one_in(3)))
            return snapshot();
        const auto one =
            frozen_.begin() + static_cast<std::ptrdiff_t>(choices_.below(frozen_.size()));
        thaw(*one);
        frozen_.erase(one);
    }

    static void thaw(const Frozen& frozen) {
        agree(dump_sequence(frozen.graph.get()) == frozen.answers, "a snapshot changed");
    }

    void compact() {
        expect(make("a refused compaction", [&] { return compactor_(graph_.get()); }),
               GRAPH_LITE_OK, "compact");
        compare("the graph beside a finished compaction");
    }

    Choices choices_;
    unsigned check_every_;
    std::string path_;
    Attempt attempt_;
    Compactor compactor_;
    Graph graph_;
    Shadow shadow_;
    Shadow scratch_;
    std::vector<Frozen> frozen_;
};

} // namespace graph_lite_test
