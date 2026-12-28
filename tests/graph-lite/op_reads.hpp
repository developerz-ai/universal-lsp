// What op_sequence.hpp asks a graph for: walks, paths and algorithms with random
// arguments, held against the textbook versions in algo_reference.hpp. Also the
// bytes the sequence is decided by, and the exception a difference is.
#pragma once

#include "graph-lite.h"

#include "algo_reference.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace graph_lite_test {

class Mismatch : public std::logic_error {
public:
    using std::logic_error::logic_error;
};

inline void agree(bool same, const char* what) {
    if (!same)
        throw Mismatch(std::string("differs from the shadow: ") + what);
}

inline void expect(graph_lite_status got, graph_lite_status want, const char* what) {
    if (got != want)
        throw Mismatch(std::string(what) + ": " + graph_lite_status_string(got) + ", expected " +
                       graph_lite_status_string(want));
}

// Decisions, read off a run of bytes. Past the end every one is 0.
class Choices {
public:
    explicit Choices(std::span<const uint8_t> bytes) : bytes_(bytes) {}

    [[nodiscard]] bool done() const { return at_ >= bytes_.size(); }

    uint8_t byte() { return done() ? uint8_t{0} : bytes_[at_++]; }

    // Below `limit`, which is above 0 and at most 65536 wide in effect.
    uint32_t below(size_t limit) {
        const uint32_t high = limit > 256 ? byte() : 0U;
        return static_cast<uint32_t>((high << 8 | byte()) % limit);
    }

    bool one_in(uint32_t n) { return below(n) == n - 1; }

    // Few enough to repeat; the extremes are ordinary tags.
    graph_lite_tag tag() {
        static constexpr graph_lite_tag kTags[] = {0, 1, 2, 3, UINT64_MAX, uint64_t{1} << 40};
        return kTags[below(std::size(kTags))];
    }

private:
    std::span<const uint8_t> bytes_;
    size_t at_ = 0;
};

struct FilterRelease {
    void operator()(graph_lite_filter* f) const { graph_lite_filter_destroy(f); }
};

struct TraversalRelease {
    void operator()(graph_lite_traversal* t) const { graph_lite_traversal_destroy(t); }
};

// The tag sets of one read, empty for any, and the library's handle of them.
struct Admitted {
    std::set<graph_lite_tag> nodes;
    std::set<graph_lite_tag> edges;
    std::unique_ptr<graph_lite_filter, FilterRelease> filter;

    explicit Admitted(Choices& choices) {
        graph_lite_filter* raw = nullptr;
        expect(graph_lite_filter_create(&raw), GRAPH_LITE_OK, "filter_create");
        filter.reset(raw);
        const uint32_t shape = choices.below(4);
        for (uint32_t k = 0; k < 3 && (shape & 1U) != 0; ++k)
            nodes.insert(choices.tag());
        for (uint32_t k = 0; k < 3 && (shape & 2U) != 0; ++k)
            edges.insert(choices.tag());
        for (const graph_lite_tag tag : nodes)
            expect(graph_lite_filter_add_node_tag(raw, tag), GRAPH_LITE_OK, "add_node_tag");
        for (const graph_lite_tag tag : edges)
            expect(graph_lite_filter_add_edge_tag(raw, tag), GRAPH_LITE_OK, "add_edge_tag");
    }
};

// A walk's start is admitted whatever its tag: the admitted subgraph plus it.
struct Around {
    Model model;
    size_t start;

    Around(const graph_lite_graph* g, const Admitted& admitted, graph_lite_id origin)
        : model(g, admitted.nodes, admitted.edges), start(0) {
        const auto found = model.index.find(origin);
        if (found != model.index.end()) {
            start = found->second;
            return;
        }
        start = model.size();
        model.index[origin] = start;
        model.ids.push_back(origin);
        model.out.emplace_back();
        model.in.emplace_back();
        for (const graph_lite_id e : drain(g, GRAPH_LITE_CURSOR_EDGES)) {
            graph_lite_id from = 0;
            graph_lite_id to = 0;
            graph_lite_tag tag = 0;
            (void)graph_lite_edge_info(g, e, &from, &to, &tag);
            const bool touches = from == origin || to == origin;
            if (!touches || (!admitted.edges.empty() && !admitted.edges.contains(tag)) ||
                !model.index.contains(from) || !model.index.contains(to))
                continue;
            model.out[model.index[from]].push_back(model.index[to]);
            model.in[model.index[to]].push_back(model.index[from]);
        }
    }
};

template <typename Attempt>
void read_walk(const graph_lite_graph* g, graph_lite_id start, Choices& choices, Attempt& attempt) {
    const Admitted admitted(choices);
    const bool deep = choices.one_in(3);
    const bool reverse = choices.one_in(2);
    const uint64_t depth = deep || choices.one_in(2) ? UINT64_MAX : choices.below(5);
    const uint64_t results = choices.one_in(3) ? choices.below(12) : UINT64_MAX;
    graph_lite_traversal* raw = nullptr;
    expect(attempt(
               [&] {
                   return graph_lite_traversal_open_filtered(
                       g, start, deep ? GRAPH_LITE_WALK_DEPTH_FIRST : GRAPH_LITE_WALK_BREADTH_FIRST,
                       reverse ? GRAPH_LITE_WALK_REVERSE : GRAPH_LITE_WALK_FORWARD,
                       admitted.filter.get(), depth, results, &raw);
               },
               [&] { agree(raw == nullptr, "a refused walk was published"); }),
           GRAPH_LITE_OK, "traversal_open");
    const std::unique_ptr<graph_lite_traversal, TraversalRelease> walk(raw);
    std::vector<graph_lite_id> yielded;
    for (graph_lite_id id = 0; graph_lite_traversal_next(raw, &id) == GRAPH_LITE_OK;)
        yielded.push_back(id);
    const Around around(g, admitted, start);
    std::set<graph_lite_id> within{start};
    for (const size_t v : reach(around.model, around.start, depth, reverse))
        within.insert(around.model.ids[v]);
    agree(yielded.size() == std::min<uint64_t>(within.size(), results), "how many a walk yields");
    agree(yielded.empty() || yielded.front() == start, "a walk begins at its start");
    const std::set<graph_lite_id> distinct(yielded.begin(), yielded.end());
    agree(distinct.size() == yielded.size(), "a walk yields a node once");
    agree(std::includes(within.begin(), within.end(), distinct.begin(), distinct.end()),
          "a walk yields what it may reach");
    int partial = -1;
    expect(graph_lite_traversal_partial(raw, &partial), GRAPH_LITE_OK, "traversal_partial");
    const size_t all = reach(around.model, around.start, UINT64_MAX, reverse).size() + 1;
    agree(partial == (yielded.size() < all ? 1 : 0), "whether a walk is partial");
}

template <typename Attempt>
void read_path(const graph_lite_graph* g, graph_lite_id start, graph_lite_id target,
               Choices& choices, Attempt& attempt) {
    const Admitted admitted(choices);
    const bool reverse = choices.one_in(2);
    std::vector<graph_lite_id> path(graph_lite_node_count(g) + 1);
    constexpr uint64_t kUntouched = UINT64_MAX;
    uint64_t length = kUntouched;
    const graph_lite_status status = attempt(
        [&] {
            return graph_lite_shortest_path_filtered(
                g, start, target, reverse ? GRAPH_LITE_WALK_REVERSE : GRAPH_LITE_WALK_FORWARD,
                admitted.filter.get(), path.data(), path.size(), &length);
        },
        [&] { agree(length == kUntouched, "a refused path wrote its length"); });
    // The start alone bypasses the node filter; the target does not.
    const Around around(g, admitted, start);
    const auto goal = around.model.index.find(target);
    uint64_t hops = start == target ? 0 : UINT64_MAX;
    if (hops != 0 && goal != around.model.index.end()) {
        size_t before = 0;
        for (uint64_t depth = 1; hops == UINT64_MAX; ++depth) {
            const std::vector<size_t> found = reach(around.model, around.start, depth, reverse);
            if (std::find(found.begin(), found.end(), goal->second) != found.end())
                hops = depth;
            if (std::exchange(before, found.size()) == found.size())
                break; // a step further reaches nothing new
        }
    }
    if (hops == UINT64_MAX) {
        expect(status, GRAPH_LITE_ERR_NO_PATH, "shortest_path");
        agree(length == 0, "the length of no path");
        return;
    }
    expect(status, GRAPH_LITE_OK, "shortest_path");
    agree(length == hops + 1, "the length of a shortest path");
    agree(path.front() == start && path[length - 1] == target, "a path's ends");
    for (uint64_t i = 0; i + 1 < length; ++i) {
        const size_t here = around.model.index.at(path[i]);
        const size_t next = around.model.index.at(path[i + 1]);
        const std::vector<size_t>& steps = reverse ? around.model.in[here] : around.model.out[here];
        agree(std::find(steps.begin(), steps.end(), next) != steps.end(), "a step of a path");
    }
}

template <typename Attempt>
void read_algorithms(const graph_lite_graph* g, Choices& choices, Attempt& attempt) {
    const Admitted admitted(choices);
    const graph_lite_filter* const filter = admitted.filter.get();
    const Model model(g, admitted.nodes, admitted.edges);
    const uint64_t n = model.size();
    constexpr uint64_t kUntouched = UINT64_MAX;
    std::vector<graph_lite_id> ids(n + 1);
    std::vector<graph_lite_id> labels(n + 1);
    std::vector<float> scores(n + 1);
    const auto run = [&](const char* what, auto&& call) {
        uint64_t count = kUntouched;
        expect(attempt([&] { return call(&count); },
                       [&] { agree(count == kUntouched, "a refused algorithm wrote"); }),
               GRAPH_LITE_OK, what);
        agree(count == n && std::equal(model.ids.begin(), model.ids.end(), ids.begin()), what);
    };
    const auto labelled = [&](const Ids& want) {
        return std::equal(want.begin(), want.end(), labels.begin());
    };
    const uint32_t which = choices.below(4);
    if (which == 0) {
        run("pagerank", [&](uint64_t* count) {
            return graph_lite_pagerank(g, filter, 0.85, 8, 0.0, nullptr, 0, ids.data(),
                                       scores.data(), ids.size(), count);
        });
        const std::vector<double> want = pagerank(model, 0.85, 8);
        for (size_t v = 0; v < n; ++v)
            agree(std::fabs(static_cast<double>(scores[v]) - want[v]) < 1e-6, "a rank");
    } else if (which == 1) {
        run("scc", [&](uint64_t* count) {
            return graph_lite_scc(g, filter, ids.data(), labels.data(), ids.size(), count, nullptr);
        });
        agree(labelled(scc(model)), "strongly connected components");
    } else if (which == 2) {
        run("wcc", [&](uint64_t* count) {
            return graph_lite_wcc(g, filter, ids.data(), labels.data(), ids.size(), count, nullptr);
        });
        agree(labelled(wcc(model)), "weakly connected components");
    } else {
        run("label_propagation", [&](uint64_t* count) {
            return graph_lite_label_propagation(g, filter, 5, ids.data(), labels.data(), ids.size(),
                                                count, nullptr);
        });
        agree(labelled(label_propagation(model, 5)), "communities");
    }
}

template <typename Attempt>
void read_random(const graph_lite_graph* g, Choices& choices, Attempt& attempt) {
    const std::vector<graph_lite_id> nodes = drain(g, GRAPH_LITE_CURSOR_NODES);
    // The references are cubic: on a large graph only what one start reaches is asked.
    const uint32_t which = choices.below(nodes.size() > 120 ? 2 : 3);
    if (nodes.empty())
        return;
    const graph_lite_id start = nodes[choices.below(nodes.size())];
    if (which == 0)
        read_walk(g, start, choices, attempt);
    else if (which == 1)
        read_path(g, start, nodes[choices.below(nodes.size())], choices, attempt);
    else
        read_algorithms(g, choices, attempt);
}

} // namespace graph_lite_test
