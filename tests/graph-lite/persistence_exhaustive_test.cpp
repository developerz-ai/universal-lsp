// Every way to damage a small file, tried: each bit of each byte flipped, each
// length cut, and each byte set to other values with every checksum made right
// again, as a writer with a bug or an ill will would. The first two are refused,
// always. The third is refused too, or it is another graph's own file: what a
// load accepts it holds exactly, so that nothing is accepted and misread.
//
// In memory, through the library's own decoder: a run costs no file. Each sweep
// is cut into shards, for parallel runs and the time one test may take.
#include "graph-lite.h"

#include "fuzz/fuzz_support.h"
#include "model_test_support.h"
#include "persistence_image.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <tuple>
#include <vector>

namespace {

using v2::Bytes;

struct Sample {
    const char* name;
    Bytes bytes;
};

Bytes saved(const GraphPtr& graph) {
    return fuzz::save(graph.get());
}

// Every section filled, every value kind, a removed id between live ones, a tag
// nobody carries any more, parallel edges and a loop.
GraphPtr full() {
    GraphPtr g = make_graph();
    Ids nodes;
    for (const graph_lite_tag tag : {5U, 6U, 5U, 7U, 9U, 6U})
        nodes.push_back(add_node(g.get(), tag));
    Ids edges;
    const std::vector<std::pair<int, int>> ends{{0, 1}, {1, 2}, {0, 1}, {3, 3}, {2, 0}, {5, 3}};
    for (const auto& [from, to] : ends)
        edges.push_back(add_edge(g.get(), nodes[static_cast<size_t>(from)],
                                 nodes[static_cast<size_t>(to)],
                                 static_cast<graph_lite_tag>(10 + from % 2)));
    EXPECT_EQ(graph_lite_remove_node(g.get(), nodes[4]), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_remove_edge(g.get(), edges[1]), GRAPH_LITE_OK);
    const auto n = GRAPH_LITE_NODE;
    EXPECT_EQ(graph_lite_set_string(g.get(), n, nodes[0], "name", "alpha"), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_string(g.get(), n, nodes[1], "name", ""), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_int(g.get(), n, nodes[1], "", -1), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_double(g.get(), n, nodes[2], "w", 0.5), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_bool(g.get(), GRAPH_LITE_EDGE, edges[0], "on", 1), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_EDGE, edges[5], "w", 7), GRAPH_LITE_OK);
    return g;
}

const std::vector<Sample>& samples() {
    static const std::vector<Sample> all = [] {
        const GraphPtr lone = make_graph();
        add_node(lone.get(), 3);
        v2::Image newer = v2::parse(saved(full())); // a section this reader skips
        newer.sections.insert(newer.sections.begin() + 4, v2::Section{4242, 0, 4, Bytes(36, 0xAB)});
        return std::vector<Sample>{{"empty", saved(make_graph())},
                                   {"one node", saved(lone)},
                                   {"every section", saved(full())},
                                   {"an optional section", v2::build(newer)}};
    }();
    return all;
}

struct Outcome {
    graph_lite_status status;
    uint64_t offset = 0;
    fuzz::Graph graph;
};

Outcome load(const Bytes& bytes) {
    Outcome out{};
    out.status = fuzz::load(bytes, &out.graph, &out.offset);
    EXPECT_LE(out.offset, bytes.size());
    return out;
}

// A property as a reader sees it: the strings, not where they lie.
using Property = std::tuple<uint8_t, uint64_t, std::string, uint8_t, uint64_t, std::string>;

std::vector<Property> properties(v2::Image image) {
    const v2::Section& records = image.at(v2::kProperties);
    const v2::Section& strings = image.at(v2::kStrings);
    const auto text = [&](uint64_t offset) {
        return std::string(reinterpret_cast<const char*>(&strings.bytes.at(offset)));
    };
    std::vector<Property> out;
    for (size_t r = 0; r < records.count(); ++r) {
        const uint8_t kind = records.bytes[32 * r + 25];
        const bool string = kind == GRAPH_LITE_VALUE_STRING;
        const uint64_t value = records.u64(4 * r + 1);
        out.emplace_back(records.bytes[32 * r + 24], records.u64(4 * r),
                         text(records.u64(4 * r + 2)), kind, string ? 0 : value,
                         string ? text(value) : "");
    }
    return out;
}

// The file holds the graph it was read as: every section as saved again, but
// for optional ones, which are skipped, and for where strings lie: a writer may
// let records share one, or leave one unused.
void expect_read_exactly(const Bytes& file, const graph_lite_graph* graph) {
    const Bytes again = fuzz::save(graph);
    if (again == file)
        return;
    v2::Image read = v2::parse(file);
    v2::Image held = v2::parse(again);
    EXPECT_EQ(read.next_node, held.next_node);
    EXPECT_EQ(read.next_edge, held.next_edge);
    EXPECT_EQ(properties(read), properties(held));
    for (const v2::Section& section : held.sections)
        if (section.kind != v2::kProperties && section.kind != v2::kStrings) {
            EXPECT_EQ(read.at(section.kind).bytes, section.bytes) << "section " << section.kind;
        }
}

constexpr size_t kShards = 16;

class ExhaustiveDamage : public ::testing::TestWithParam<size_t> {
protected:
    // fn(sample, byte) for this shard's bytes of every sample.
    template <typename Fn>
    static void each_byte(Fn&& fn) {
        for (const Sample& sample : samples())
            for (size_t at = GetParam(); at < sample.bytes.size(); at += kShards) {
                SCOPED_TRACE(std::string(sample.name) + ", byte " + std::to_string(at));
                fn(sample.bytes, at);
                if (HasFailure())
                    return;
            }
    }
};

TEST_P(ExhaustiveDamage, EveryFlippedBitIsRefused) {
    each_byte([](const Bytes& whole, size_t at) {
        for (int bit = 0; bit < 8; ++bit) {
            Bytes damaged = whole;
            damaged[at] = static_cast<unsigned char>(damaged[at] ^ (1U << bit));
            const Outcome outcome = load(damaged);
            const bool version = at == 8 || at == 9;
            EXPECT_EQ(outcome.status,
                      version ? GRAPH_LITE_ERR_VERSION_MISMATCH : GRAPH_LITE_ERR_CORRUPT)
                << "bit " << bit;
            EXPECT_LE(outcome.offset, at) << "named past the damage";
        }
    });
}

TEST_P(ExhaustiveDamage, EveryCutIsRefusedAtTheCut) {
    each_byte([](const Bytes& whole, size_t length) {
        const Outcome outcome =
            load({whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length)});
        EXPECT_EQ(outcome.status, GRAPH_LITE_ERR_CORRUPT);
        EXPECT_EQ(outcome.offset, length);
    });
}

TEST_P(ExhaustiveDamage, DamageUnderRightChecksumsIsRefusedOrReadExactly) {
    size_t accepted = 0;
    each_byte([&accepted](const Bytes& whole, size_t at) {
        const auto was = whole[at];
        for (const int value : {was ^ 1, was ^ 0x80, was + 1, was - 1, 0, 0xFF}) {
            Bytes damaged = whole;
            damaged[at] = static_cast<unsigned char>(value);
            if (damaged == whole)
                continue;
            fuzz::reseal(damaged);
            const Outcome outcome = load(damaged);
            if (outcome.status != GRAPH_LITE_OK)
                continue;
            ++accepted;
            expect_read_exactly(damaged, outcome.graph.get());
        }
    });
    EXPECT_GT(accepted, 0U) << "another tag or another value is another graph";
}

// Two at once: a count and the array it counts, an offset and what it names.
TEST_P(ExhaustiveDamage, TwoDamagedFieldsAreRefusedOrReadExactly) {
    std::mt19937_64 rng(GetParam() + 1);
    const Bytes& whole = samples()[2].bytes;
    constexpr size_t kPairs = 4000;
    for (size_t pair = 0; pair < kPairs && !HasFailure(); ++pair) {
        Bytes damaged = whole;
        for (int field = 0; field < 2; ++field) {
            // Small steps reach a neighbour's value, which is the plausible one.
            const size_t at = 24 + rng() % (whole.size() - 24);
            damaged[at] = static_cast<unsigned char>(damaged[at] + rng() % 5 + 254);
        }
        fuzz::reseal(damaged);
        SCOPED_TRACE("pair " + std::to_string(pair));
        const Outcome outcome = load(damaged);
        if (outcome.status == GRAPH_LITE_OK)
            expect_read_exactly(damaged, outcome.graph.get());
    }
}

INSTANTIATE_TEST_SUITE_P(Shards, ExhaustiveDamage, ::testing::Range(size_t{0}, kShards));

// The table says where each section is, in whatever order they come.
TEST(GraphLitePersistenceImage, SectionsInAnotherOrderAreTheSameGraph) {
    const Bytes whole = saved(full());
    std::mt19937_64 rng(9);
    for (int round = 0; round < 50; ++round) {
        v2::Image image = v2::parse(whole);
        std::shuffle(image.sections.begin(), image.sections.end(), rng);
        const Outcome outcome = load(v2::build(image));
        ASSERT_EQ(outcome.status, GRAPH_LITE_OK) << "round " << round;
        ASSERT_EQ(fuzz::save(outcome.graph.get()), whole) << "round " << round;
    }
}

// The first id, the last and their number say that these follow each other. They
// do not, and only a look at every one of them tells.
TEST(GraphLitePersistenceImage, IdsOutOfOrderBetweenTheRightEndsAreRefused) {
    const GraphPtr graph = make_graph();
    for (int node = 0; node < 4; ++node)
        add_node(graph.get(), 1);
    v2::Image image = v2::parse(saved(graph));
    image.at(v2::kNodeIds).set64(1, 3);
    image.at(v2::kNodeIds).set64(2, 2);
    const Bytes swapped = v2::build(image);
    const Outcome outcome = load(swapped);
    EXPECT_EQ(outcome.status, GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(outcome.offset, v2::offset_of(swapped, v2::kNodeIds) + 16);
}

// From a mebibyte on a section starts on a page: the writer and the page that
// says so (persistence_image.h is written from it) agree there too.
TEST(GraphLitePersistenceImage, LargeSectionsLieWhereTheFormatSays) {
    const GraphPtr graph = full();
    const std::string text((1 << 20) + 5, 't');
    ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, 1, "text", text.c_str()),
              GRAPH_LITE_OK);
    const Bytes whole = saved(graph);
    EXPECT_EQ(v2::offset_of(whole, v2::kStrings) % 4096, 0U);
    EXPECT_EQ(v2::build(v2::parse(whole)), whole);
}

} // namespace
