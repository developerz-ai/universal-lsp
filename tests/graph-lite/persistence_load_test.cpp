// Format v2 load refusals. Integrity first (bit flips land on the damaged
// byte or the start of its 64 KiB block), then structure: files crafted with
// persistence_image.h carry valid checksums, so they reach the checks that
// stand between a well-hashed file and an out-of-range index.
#include "graph-lite.h"

#include "model_test_support.h"
#include "persistence_image.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {
using v2::Bytes;

// Four nodes over three tags, six edges in both directions, every value kind.
GraphPtr sample() {
    GraphPtr g = make_graph();
    const auto a = add_node(g.get(), 1), b = add_node(g.get(), 2);
    const auto c = add_node(g.get(), 1), d = add_node(g.get(), 3);
    const auto first = add_edge(g.get(), a, b, 10);
    add_edge(g.get(), b, c, 10);
    add_edge(g.get(), a, c, 11);
    add_edge(g.get(), c, a, 10);
    add_edge(g.get(), d, d, 12);
    add_edge(g.get(), b, a, 11);
    EXPECT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, a, "name", "alpha"), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, a, "z", 1), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, b, "n", 5), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_bool(g.get(), GRAPH_LITE_NODE, c, "flag", 1), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_set_double(g.get(), GRAPH_LITE_EDGE, first, "w", 0.5), GRAPH_LITE_OK);
    return g;
}

Bytes saved(const graph_lite_graph* graph) {
    TempFile file("saved.bin");
    EXPECT_EQ(graph_lite_save(graph, file.path.c_str(), nullptr), GRAPH_LITE_OK);
    return v2::read_file(file.path);
}

struct Result {
    graph_lite_status status;
    uint64_t offset;
    GraphPtr graph;
};

Result load(const Bytes& bytes) {
    TempFile file("load.bin");
    v2::write_file(file.path, bytes);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    const graph_lite_status status = graph_lite_load(file.path.c_str(), &raw, &offset);
    if (status != GRAPH_LITE_OK) {
        EXPECT_EQ(raw, nullptr) << "a refused load must not publish a graph";
    }
    return {status, offset, GraphPtr(raw)};
}

void expect_corrupt(const Bytes& bytes, uint64_t offset) {
    const Result result = load(bytes);
    EXPECT_EQ(result.status, GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(result.offset, offset);
}

// Re-seal the table and header hashes after editing a row or header field.
void reseal(Bytes& bytes) {
    const uint32_t rows = v2::get32(&bytes[12]);
    v2::put64(&bytes[48], XXH3_64bits(&bytes[64], 64 * size_t{rows}));
    v2::put64(&bytes[56], XXH3_64bits(bytes.data(), 56));
}

// The offset a single damaged byte must be reported at: its own offset for
// fields checked before any hash (magic, padding), else the start of the
// smallest hashed region that holds it.
uint64_t expected_offset(const Bytes& file, uint64_t byte) {
    if (byte < 8)
        return byte;
    if (byte < 64)
        return 0;
    const uint32_t rows = v2::get32(&file[12]);
    if (byte < 64 + 64 * uint64_t{rows})
        return 64;
    for (uint32_t i = 0; i < rows; ++i) {
        const unsigned char* r = &file[64 + 64 * size_t{i}];
        const uint64_t offset = v2::get64(r + 8), length = v2::get64(r + 16);
        if (byte >= offset && byte < offset + length)
            return v2::get32(r) == v2::kBlocks
                       ? offset
                       : offset + (byte - offset) / v2::kBlockBytes * v2::kBlockBytes;
    }
    return byte; // padding
}

// The format lets records share one string offset, a key's as well as a value's
// (our writer never does). A loader may read such a string once, but every cell
// still owns its own reference: dropping one value leaves the others intact.
// Short strings and long ones, which a load treats apart.
TEST(GraphLitePersistenceV2, SharedStringOffsetsKeepOwnReferences) {
    for (const size_t length : {size_t{0}, size_t{1}, size_t{63}, size_t{64}, size_t{5000}}) {
        SCOPED_TRACE(length);
        const std::string value(length, 's');
        const std::string key(length, 'k');
        GraphPtr g = make_graph();
        const auto a = add_node(g.get()), b = add_node(g.get());
        ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, a, key.c_str(), value.c_str()),
                  GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_set_string(g.get(), GRAPH_LITE_NODE, b, key.c_str(), "other"),
                  GRAPH_LITE_OK);
        v2::Image image = v2::parse(saved(g.get()));
        v2::Section& records = image.at(v2::kProperties);
        records.set64(4 + 1, records.u64(1)); // record 1's value -> record 0's string
        records.set64(4 + 2, records.u64(2)); // and its key -> record 0's key
        Result result = load(v2::build(image));
        ASSERT_EQ(result.status, GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_remove_property(result.graph.get(), GRAPH_LITE_NODE, a, key.c_str()),
                  GRAPH_LITE_OK);
        std::string text(length + 1, '\0');
        size_t read = 0;
        ASSERT_EQ(graph_lite_get_string(result.graph.get(), GRAPH_LITE_NODE, b, key.c_str(),
                                        text.data(), text.size(), &read),
                  GRAPH_LITE_OK);
        EXPECT_EQ(read, length);
        EXPECT_STREQ(text.c_str(), value.c_str());
    }
}

// Two damaged entries in one long adjacency run: the earlier one is reported,
// though a neighbour and an edge index are read at different times.
TEST(GraphLitePersistenceV2, TheFirstOfTwoBadEntriesInALongRunIsNamed) {
    const GraphPtr graph = sample();
    for (int i = 0; i < 64; ++i)
        add_edge(graph.get(), 1, 4, 1);
    v2::Image image = v2::parse(saved(graph.get()));
    image.at(v2::kOutEdge).set32(16, UINT32_MAX);
    const Bytes later = v2::build(image);
    expect_corrupt(later, v2::offset_of(later, v2::kOutEdge) + 16 * sizeof(uint32_t));
    image.at(v2::kOutNbr).set32(0, UINT32_MAX);
    const Bytes both = v2::build(image);
    expect_corrupt(both, v2::offset_of(both, v2::kOutNbr));
}

// An owner's records ascend by key, whatever the keys have in common and
// however long they are: twice the same one, and two the wrong way round, are
// refused at the second record.
TEST(GraphLitePersistenceV2, KeysOutOfOrderAreRefusedWhateverTheirLength) {
    for (const size_t length : {size_t{0}, size_t{63}, size_t{64}, size_t{5000}}) {
        SCOPED_TRACE(length);
        const std::string stem(length, 'k');
        GraphPtr g = make_graph();
        const auto node = add_node(g.get());
        for (const char* end : {"a", "b"})
            ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, node, (stem + end).c_str(), 1),
                      GRAPH_LITE_OK);
        const v2::Image image = v2::parse(saved(g.get()));
        const auto keyed = [&image](size_t first, size_t second) {
            v2::Image changed = image;
            const v2::Section from = changed.at(v2::kProperties);
            changed.at(v2::kProperties).set64(2, from.u64(first * 4 + 2));
            changed.at(v2::kProperties).set64(4 + 2, from.u64(second * 4 + 2));
            return v2::build(changed);
        };
        ASSERT_EQ(load(keyed(0, 1)).status, GRAPH_LITE_OK);
        const Bytes same = keyed(0, 0);
        expect_corrupt(same, v2::offset_of(same, v2::kProperties) + 32);
        const Bytes reversed = keyed(1, 0);
        expect_corrupt(reversed, v2::offset_of(reversed, v2::kProperties) + 32);
    }
}

// The same key is the same text, not the same offset: a save writes one a record.
TEST(GraphLitePersistenceV2, AKeyWrittenTwiceIsOneKey) {
    for (const size_t length : {size_t{1}, size_t{63}, size_t{64}, size_t{5000}}) {
        SCOPED_TRACE(length);
        const std::string key(length, 'k');
        GraphPtr g = make_graph();
        for (const auto node : {add_node(g.get()), add_node(g.get())})
            ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_NODE, node, key.c_str(), 1),
                      GRAPH_LITE_OK);
        v2::Image image = v2::parse(saved(g.get()));
        v2::Section& records = image.at(v2::kProperties);
        ASSERT_NE(records.u64(2), records.u64(4 + 2)) << "each has a copy of its own";
        records.set64(4, records.u64(0)); // both are the first node's
        const Bytes twice = v2::build(image);
        expect_corrupt(twice, v2::offset_of(twice, v2::kProperties) + 32);
    }
}

} // namespace

TEST(GraphLitePersistenceV2, BitFlipSweepNamesTheDamagedRegion) {
    const Bytes original = saved(sample().get());
    for (size_t byte = 0; byte < original.size(); ++byte) {
        SCOPED_TRACE(byte);
        Bytes damaged = original;
        damaged[byte] ^= 0x01;
        const Result result = load(damaged);
        if (byte == 8 || byte == 9) {
            EXPECT_EQ(result.status, GRAPH_LITE_ERR_VERSION_MISMATCH);
            EXPECT_EQ(result.offset, 8u);
            continue;
        }
        EXPECT_EQ(result.status, GRAPH_LITE_ERR_CORRUPT);
        EXPECT_EQ(result.offset, expected_offset(original, byte));
    }
}

TEST(GraphLitePersistenceV2, DamageDeepInALargeSectionNamesItsBlock) {
    GraphPtr graph = sample();
    const std::string value(300 * 1024, 'v');
    ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, 4, "big", value.c_str()),
              GRAPH_LITE_OK);
    Bytes bytes = saved(graph.get());
    const uint64_t strings = v2::offset_of(bytes, v2::kStrings);
    bytes[strings + 200000] ^= 0x40;
    expect_corrupt(bytes, strings + 3 * v2::kBlockBytes);
}

// Block hashes are a data section's only checksum on load, so they must cover
// it edge to edge: both sides of every block boundary and the last byte of a
// partial final block, not just a block's middle.
TEST(GraphLitePersistenceV2, BlockHashesCoverEveryByteOfAMultiBlockSection) {
    GraphPtr graph = sample();
    const std::string value(300 * 1024 + 7, 'v'); // 4 whole blocks + a partial one
    ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, 4, "big", value.c_str()),
              GRAPH_LITE_OK);
    const Bytes original = saved(graph.get());
    const uint64_t strings = v2::offset_of(original, v2::kStrings);
    const uint64_t length = v2::get64(&original[v2::row_of(original, v2::kStrings) + 16]);
    ASSERT_GT(length % v2::kBlockBytes, 0u) << "the last block must be partial";
    std::vector<uint64_t> probes{0, length - 1};
    for (uint64_t edge = v2::kBlockBytes; edge < length; edge += v2::kBlockBytes)
        probes.insert(probes.end(), {edge - 1, edge});
    for (const uint64_t at : probes) {
        SCOPED_TRACE(at);
        Bytes damaged = original;
        damaged[strings + at] ^= 0x01;
        expect_corrupt(damaged, strings + at / v2::kBlockBytes * v2::kBlockBytes);
    }
}

TEST(GraphLitePersistenceV2, EmptyMissingAndNonRegularFilesAreRefused) {
    expect_corrupt({}, 0);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 7;
    TempFile file("absent.bin");
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(graph_lite_load(file.directory.string().c_str(), &raw, &offset), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(raw, nullptr);
}

TEST(GraphLitePersistenceV2, UnknownOptionalSectionIsVerifiedThenSkipped) {
    GraphPtr source = sample();
    v2::Image image = v2::parse(saved(source.get()));
    image.sections.insert(image.sections.begin() + 3,
                          v2::Section{4242, 0, 4, Bytes(4 * 1000, 0xAB)});
    Bytes bytes = v2::build(image);
    Result result = load(bytes);
    ASSERT_EQ(result.status, GRAPH_LITE_OK);
    EXPECT_EQ(saved(result.graph.get()), saved(source.get())) << "skipped, not carried";
    // Skipped is not unverified.
    bytes[v2::offset_of(bytes, 4242) + 10] ^= 1;
    expect_corrupt(bytes, v2::offset_of(bytes, 4242));
}

TEST(GraphLitePersistenceV2, UnknownRequiredSectionNeedsANewerReader) {
    v2::Image image = v2::parse(saved(sample().get()));
    image.sections.insert(image.sections.begin(), v2::Section{4242, 1, 1, Bytes(5, 1)});
    const Bytes bytes = v2::build(image);
    const Result result = load(bytes);
    EXPECT_EQ(result.status, GRAPH_LITE_ERR_VERSION_MISMATCH);
    EXPECT_EQ(result.offset, v2::row_of(bytes, 4242));
}

// Each mutation keeps every checksum valid; the offset names the element.
TEST(GraphLitePersistenceV2, StructuralDamageIsRefusedAtTheElement) {
    const Bytes original = saved(sample().get());

    struct Case {
        const char* name;
        std::function<void(v2::Image&)> mutate;
        std::function<uint64_t(const Bytes&)> offset;
    };

    const auto at = [](uint32_t kind, uint64_t delta) {
        return [=](const Bytes& file) { return v2::offset_of(file, kind) + delta; };
    };
    const auto row = [](uint32_t kind, uint64_t delta) {
        return [=](const Bytes& file) { return v2::row_of(file, kind) + delta; };
    };
    const auto set64 = [](uint32_t kind, size_t i, uint64_t value) {
        return [=](v2::Image& image) { image.at(kind).set64(i, value); };
    };
    const auto set32 = [](uint32_t kind, size_t i, uint32_t value) {
        return [=](v2::Image& image) { image.at(kind).set32(i, value); };
    };
    const auto property_byte = [](size_t record, size_t field, unsigned char value) {
        return [=](v2::Image& image) {
            image.at(v2::kProperties).bytes.at(32 * record + field) = value;
        };
    };
    const std::vector<Case> cases = {
        {"zero node id", set64(v2::kNodeIds, 0, 0), at(v2::kNodeIds, 0)},
        {"descending node ids", set64(v2::kNodeIds, 1, 1), at(v2::kNodeIds, 8)},
        {"descending edge ids", set64(v2::kEdgeIds, 2, 2), at(v2::kEdgeIds, 16)},
        {"next node id not above the ids", [](v2::Image& i) { i.next_node = 4; },
         [](const Bytes&) { return uint64_t{24}; }},
        {"next edge id not above the ids", [](v2::Image& i) { i.next_edge = 6; },
         [](const Bytes&) { return uint64_t{32}; }},
        {"edge endpoint out of range", set32(v2::kEdgeFrom, 1, 4), at(v2::kEdgeFrom, 4)},
        {"node tag code out of range", set32(v2::kNodeTags, 2, 3), at(v2::kNodeTags, 8)},
        {"edge tag code out of range", set32(v2::kEdgeTags, 0, 3), at(v2::kEdgeTags, 0)},
        // Codes 0,1,0,2 renumbered 0,2,0,1: the same graph under another
        // numbering would save back differently, so it is not canonical.
        {"node tag codes not in first-use order",
         [](v2::Image& i) {
             i.at(v2::kNodeTags).set32(1, 2);
             i.at(v2::kNodeTags).set32(3, 1);
         },
         at(v2::kNodeTags, 4)},
        {"offsets not starting at zero", set64(v2::kOutOff, 0, 1), at(v2::kOutOff, 0)},
        {"offsets decreasing", set64(v2::kInOff, 1, 9), at(v2::kInOff, 8)},
        {"slice holds another node's edge", set32(v2::kOutEdge, 0, 1), at(v2::kOutEdge, 0)},
        {"neighbor disagrees with the edge", set32(v2::kInNbr, 0, 3), at(v2::kInNbr, 0)},
        {"posting member under the wrong tag", set32(v2::kNodePostingMembers, 0, 1),
         at(v2::kNodePostingMembers, 0)},
        {"posting offsets not ending at the count", set64(v2::kEdgePostingOff, 3, 5),
         at(v2::kEdgePostingOff, 24)},
        {"repeated tag value", set64(v2::kNodeTagValues, 1, 1), at(v2::kNodeTagValues, 8)},
        {"count disagrees with the node count",
         [](v2::Image& i) { i.at(v2::kNodeTags).bytes.resize(12); }, row(v2::kNodeTags, 32)},
        {"missing known section",
         [](v2::Image& i) {
             std::erase_if(i.sections, [](auto& s) { return s.kind == v2::kInOff; });
         },
         [](const Bytes&) { return uint64_t{64}; }},
        {"owner kind out of range", property_byte(0, 24, 2), at(v2::kProperties, 24)},
        {"value kind out of range", property_byte(0, 25, 4), at(v2::kProperties, 25)},
        {"nonzero record padding", property_byte(0, 31, 1), at(v2::kProperties, 31)},
        {"key offset past the strings", property_byte(0, 16 + 7, 1), at(v2::kProperties, 16)},
        {"string value offset inside a string",
         [](v2::Image& i) {
             v2::Section& records = i.at(v2::kProperties);
             records.set64(1, records.u64(1) + 1); // record 0's value ("alpha"), one byte in
         },
         at(v2::kProperties, 8)},
        {"key offset inside a string",
         [](v2::Image& i) {
             v2::Section& records = i.at(v2::kProperties);
             records.set64(2, records.u64(2) + 1); // record 0's key, one byte in
         },
         at(v2::kProperties, 16)},
        {"unterminated last string", [](v2::Image& i) { i.at(v2::kStrings).bytes.back() = 'x'; },
         at(v2::kProperties, 32 * 4 + 16)},
        {"boolean other than 0 or 1", property_byte(3, 8, 2), at(v2::kProperties, 32 * 3 + 8)},
        {"owner that does not exist", property_byte(0, 0, 9), at(v2::kProperties, 0)},
        {"records out of order", property_byte(1, 0, 2), at(v2::kProperties, 32 * 2)},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        v2::Image image = v2::parse(original);
        c.mutate(image);
        const Bytes bytes = v2::build(image);
        expect_corrupt(bytes, c.offset(bytes));
    }
}

TEST(GraphLitePersistenceV2, LargeAdjacencyChecksInRangeNeighborsAndEdgeOwners) {
    for (const size_t extra_edges : {0U, 150000U}) { // on both sides of the scratch budget
        SCOPED_TRACE(extra_edges);
        const GraphPtr graph = sample();
        for (size_t i = 0; i < extra_edges; ++i)
            add_edge(graph.get(), 1, 4, 10);
        const Bytes original = saved(graph.get());
        const Result valid = load(original);
        ASSERT_EQ(valid.status, GRAPH_LITE_OK);
        EXPECT_EQ(saved(valid.graph.get()), original);
        for (const uint32_t kind : {v2::kOutNbr, v2::kInNbr, v2::kOutEdge, v2::kInEdge}) {
            SCOPED_TRACE(kind);
            v2::Image image = v2::parse(original);
            auto& list = image.at(kind);
            // Edge 2 has dense index 1 and neither endpoint is the last slice's owner (node 4).
            const bool neighbor = kind == v2::kOutNbr || kind == v2::kInNbr;
            const auto& offsets = image.at(kind == v2::kOutEdge ? v2::kOutOff : v2::kInOff);
            const size_t p = neighbor ? list.count() - 1 : static_cast<size_t>(offsets.u64(3));
            list.set32(p, neighbor ? (list.u32(p) + 1) % 4 : 1);
            const Bytes damaged = v2::build(image);
            expect_corrupt(damaged, v2::offset_of(damaged, kind) + 4 * p);
        }
    }
}

TEST(GraphLitePersistenceV2, LayoutDamageBehindValidHashesIsRefused) {
    const Bytes original = saved(sample().get());
    const auto edit = [&](const std::function<void(Bytes&)>& fn, uint64_t offset) {
        Bytes bytes = original;
        fn(bytes);
        reseal(bytes);
        expect_corrupt(bytes, offset);
    };
    edit([](Bytes& b) { b[10] = 1; }, 10);
    edit([](Bytes& b) { b[44] = 1; }, 40);
    edit([](Bytes& b) { v2::put32(&b[12], 0); }, 12);
    const uint64_t row = v2::row_of(original, v2::kEdgeIds);
    edit([&](Bytes& b) { b[row + 4] = 3; }, row + 4);   // unknown flag bit
    edit([&](Bytes& b) { b[row + 24] = 4; }, row + 24); // wrong element size
    edit([&](Bytes& b) { b[row + 50] = 1; }, row + 50); // reserved row bytes
    const auto bump = [](unsigned char& byte) { byte = static_cast<unsigned char>(byte + 8); };
    edit([&](Bytes& b) { bump(b[row + 8]); }, row + 8);            // misplaced section
    edit([&](Bytes& b) { bump(b[row + 16]); }, row + 16);          // length != count * size
    edit([&](Bytes& b) { v2::put32(&b[row], v2::kBlocks); }, row); // block table not last
    // Bytes after the block table, with a size field that agrees.
    Bytes longer = original;
    longer.resize(original.size() + 64, 0);
    v2::put64(&longer[16], longer.size());
    reseal(longer);
    expect_corrupt(longer, original.size());
    // Padding sits outside every hash, so it is checked byte by byte.
    Bytes padded = original;
    const uint64_t first = v2::offset_of(original, v2::kNodeIds);
    const uint64_t end = first + v2::get64(&original[v2::row_of(original, v2::kNodeIds) + 16]);
    ASSERT_LT(end, v2::offset_of(original, v2::kNodeTags));
    padded[end] = 1;
    expect_corrupt(padded, end);
}

// The block table itself has no blocks, so only its row hash matters on load.
TEST(GraphLitePersistenceV2, BlockHashesAloneVouchForSectionBytes) {
    GraphPtr source = sample();
    const Bytes original = saved(source.get());
    Bytes stale = original;
    const uint64_t row = v2::row_of(original, v2::kEdgeIds);
    stale[row + 40] ^= 0xFF; // the section hash field
    reseal(stale);
    const Result result = load(stale);
    ASSERT_EQ(result.status, GRAPH_LITE_OK);
    EXPECT_EQ(saved(result.graph.get()), original) << "resaved with every hash recomputed";

    Bytes blocks = original;
    blocks[v2::row_of(original, v2::kBlocks) + 40] ^= 0xFF;
    reseal(blocks);
    expect_corrupt(blocks, v2::offset_of(original, v2::kBlocks));
}

TEST(GraphLitePersistenceV2, DeclaredSizeBeyondTheFileIsTruncation) {
    Bytes bytes = saved(sample().get());
    v2::put64(&bytes[16], bytes.size() + 1);
    reseal(bytes);
    expect_corrupt(bytes, bytes.size());
}

#if defined(__linux__)
// A file others may write is copied, not mapped, but only once its fixed
// header passes: a 2 TiB sparse file whose header declares 1 TiB is refused
// as CORRUPT at the size field, without copying a byte past the header.
TEST(GraphLitePersistenceV2, SharedFileIsJudgedByItsHeaderBeforeTheCopy) {
    TempFile file("shared_sparse.bin");
    Bytes header = saved(sample().get());
    header.resize(64);
    v2::put64(&header[16], uint64_t{1} << 40);
    v2::put64(&header[56], XXH3_64bits(header.data(), 56));
    v2::write_file(file.path, header);
    std::filesystem::resize_file(file.path, uint64_t{1} << 41);
    std::filesystem::permissions(file.path, std::filesystem::perms::others_write,
                                 std::filesystem::perm_options::add);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 16u); // the declared total size
}

TEST(GraphLitePersistenceV2, SparseOversizedFileIsRefusedBeforeItsBody) {
    TempFile file("sparse.bin");
    Bytes header = saved(sample().get());
    header.resize(64);
    constexpr uint64_t size = uint64_t{1} << 40;
    v2::put64(&header[16], size);
    v2::put64(&header[56], XXH3_64bits(header.data(), 56)); // header only: no table here
    v2::write_file(file.path, header);
    std::filesystem::resize_file(file.path, size);
    // A private file is mapped, not copied, so rejection skips reading the body.
    std::filesystem::permissions(file.path, std::filesystem::perms::owner_read |
                                                std::filesystem::perms::owner_write);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 0;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(raw, nullptr);
    EXPECT_EQ(offset, 64u); // the table hash, over zeros
}
#endif
