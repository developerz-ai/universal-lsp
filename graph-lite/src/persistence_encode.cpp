// v2 writer. Builds the whole image in memory, then hands it to the atomic
// replacement helper. The base segment's arrays are copied verbatim — the
// seam refuses big-endian hosts, so host order IS the file's little-endian
// order — but for ids it does not store, which are written out; and every
// header and row field is written byte by byte.
#include "coordination.hpp"
#include "persistence.hpp"
#include "store.hpp"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace graph_lite::internal {
namespace {

// One cell, by reference: the key and the text are the graph's own.
struct PropertyRecord {
    uint64_t owner_id;
    std::string_view key;
    uint64_t value; // int64 / double bits / bool; string values use text
    std::string_view text;
    unsigned char owner_kind;
    unsigned char value_kind;
};

// Deterministic ordering is what makes a golden fixture meaningful: the same
// logical graph always has exactly one byte image, regardless of hash iteration.
std::vector<PropertyRecord> collect_properties(const graph_lite_graph& graph) {
    std::vector<PropertyRecord> records;
    records.reserve(static_cast<size_t>(graph.properties.cell_count()));
    const Store& store = graph.store;
    for (unsigned kind = 0; kind < 2; ++kind) {
        graph.properties.for_each(kind, [&](uint32_t owner, const std::string& key, Cell cell) {
            const bool node = kind == GRAPH_LITE_NODE;
            if (!(node ? store.node_live(owner) : store.edge_live(owner)))
                return; // tombstoned owner; compaction has not reclaimed it yet
            PropertyRecord record{.owner_id =
                                      node ? store.node_id_at(owner) : store.edge_id_at(owner),
                                  .key = key,
                                  .value = cell.payload,
                                  .text = {},
                                  .owner_kind = static_cast<unsigned char>(kind),
                                  .value_kind = cell.kind};
            if (cell.kind == GRAPH_LITE_VALUE_STRING)
                record.text = graph.properties.text(cell.payload);
            records.push_back(record);
        });
    }
    std::sort(records.begin(), records.end(), [](const PropertyRecord& a, const PropertyRecord& b) {
        if (a.owner_kind != b.owner_kind)
            return a.owner_kind < b.owner_kind;
        if (a.owner_id != b.owner_id)
            return a.owner_id < b.owner_id;
        return a.key < b.key;
    });
    return records;
}

// Keys and string values, NUL-terminated, appended in record order.
void encode_properties(const std::vector<PropertyRecord>& records,
                       std::vector<unsigned char>& table, std::vector<unsigned char>& pool) {
    const auto append = [&pool](std::string_view text) {
        const uint64_t offset = pool.size();
        pool.insert(pool.end(), text.begin(), text.end());
        pool.push_back(0);
        return offset;
    };
    size_t bytes = 0; // the pool's, so that it is allocated once
    for (const PropertyRecord& record : records)
        bytes += record.key.size() + 1 +
                 (record.value_kind == GRAPH_LITE_VALUE_STRING ? record.text.size() + 1 : 0);
    pool.reserve(bytes);
    table.assign(records.size() * kPropertyBytes, 0);
    unsigned char* row = table.data();
    for (const PropertyRecord& record : records) {
        store64(row, record.owner_id);
        store64(row + 16, append(record.key));
        store64(row + 8,
                record.value_kind == GRAPH_LITE_VALUE_STRING ? append(record.text) : record.value);
        row[24] = record.owner_kind;
        row[25] = record.value_kind;
        row += kPropertyBytes;
    }
}

std::vector<uint64_t> tag_values(const TagTable& table) {
    std::vector<uint64_t> values(table.size());
    for (uint32_t code = 0; code < table.size(); ++code)
        values[code] = table.tag(code);
    return values;
}

struct Pending {
    Kind kind;
    const void* data;
    uint64_t count;
    uint64_t offset = 0;
    uint64_t first_id = 0; // of ids that follow each other, which have no data
};

template <typename T>
Pending section(Kind kind, std::span<const T> data) {
    assert(sizeof(T) == elem_size_of(static_cast<uint32_t>(kind)));
    return {kind, data.data(), data.size()};
}

// The file lists every id, also those the base does not.
Pending id_section(Kind kind, const IdColumn& ids) {
    if (ids.empty() || !ids.listed().empty())
        return section(kind, ids.listed());
    return {kind, nullptr, ids.size(), 0, ids[0]};
}

uint64_t align_up(uint64_t value, uint64_t alignment) {
    if (value > UINT64_MAX - alignment)
        throw std::length_error("graph-lite: file size overflow");
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace

std::vector<unsigned char> encode(const graph_lite_graph& graph) {
    const Store& store = graph.store;
    // Ids issued so far, reservations included (another thread may be making
    // one, hence the lock): a reloaded graph must never issue them again. A
    // snapshot carries them already (coordination.cpp).
    std::pair<uint64_t, uint64_t> issued{store.next_node_id(), store.next_edge_id()};
    if (graph.coordination) {
        const std::lock_guard<std::mutex> lock(graph.coordination->mutex);
        issued = issued_ids(graph);
    }
    // The file holds the canonical compacted base; a store with pending work
    // is compacted aside, read-only.
    std::optional<Compaction> rebuilt;
    if (!store.is_compact())
        rebuilt.emplace(store.build_compaction());
    const BaseSegment& base = rebuilt ? *rebuilt->base : store.base();
    const std::vector<uint64_t> node_tags =
        tag_values(rebuilt ? rebuilt->node_tags : store.node_tag_table());
    const std::vector<uint64_t> edge_tags =
        tag_values(rebuilt ? rebuilt->edge_tags : store.edge_tag_table());
    std::vector<unsigned char> properties;
    std::vector<unsigned char> strings;
    encode_properties(collect_properties(graph), properties, strings);

    std::vector<Pending> sections = {
        id_section(Kind::NodeIds, base.node_ids),
        section(Kind::NodeTags, base.node_tags),
        id_section(Kind::EdgeIds, base.edge_ids),
        section(Kind::EdgeFrom, base.edge_from),
        section(Kind::EdgeTo, base.edge_to),
        section(Kind::EdgeTags, base.edge_tags),
        section(Kind::OutOff, base.out_off),
        section(Kind::OutNbr, base.out_nbr),
        section(Kind::OutEdge, base.out_edge),
        section(Kind::InOff, base.in_off),
        section(Kind::InNbr, base.in_nbr),
        section(Kind::InEdge, base.in_edge),
        section(Kind::NodeTagValues, std::span<const uint64_t>(node_tags)),
        section(Kind::EdgeTagValues, std::span<const uint64_t>(edge_tags)),
        section(Kind::NodePostingOff, base.node_postings.offsets),
        section(Kind::NodePostingMembers, base.node_postings.members),
        section(Kind::EdgePostingOff, base.edge_postings.offsets),
        section(Kind::EdgePostingMembers, base.edge_postings.members),
        {Kind::Properties, properties.data(), properties.size() / kPropertyBytes},
        {Kind::Strings, strings.data(), strings.size()},
    };
    const auto length_of = [](const Pending& s) {
        return s.count * elem_size_of(static_cast<uint32_t>(s.kind));
    };

    // Placement: back to back, each at its own alignment; the block table last.
    const uint64_t rows = sections.size() + 1;
    uint64_t cursor = kHeaderBytes + rows * kRowBytes;
    uint64_t block_count = 0;
    for (Pending& s : sections) {
        s.offset = align_up(cursor, align_of_length(length_of(s)));
        cursor = s.offset + length_of(s);
        block_count += blocks_of(length_of(s));
    }
    Pending blocks{Kind::Blocks, nullptr, block_count};
    blocks.offset = align_up(cursor, align_of_length(length_of(blocks)));
    const uint64_t total = blocks.offset + length_of(blocks);
    if (total > SIZE_MAX)
        throw std::length_error("graph-lite: file exceeds address space");

    std::vector<unsigned char> out(static_cast<size_t>(total), 0);
    // Never taken (the header alone is 64 bytes); it lets the optimizer prove
    // the image is non-empty, which -Wnull-dereference otherwise doubts.
    if (out.size() < kHeaderBytes)
        throw std::logic_error("graph-lite: image smaller than its header");
    unsigned char* image = out.data();
    static constexpr unsigned char kMagicAndVersion[10] = {
        'G', 'L', 'G', 'F', 'G', 'L', 'G', 'F', kFormatVersion & 0xff, kFormatVersion >> 8};
    std::memcpy(image + kMagicOffset, kMagicAndVersion, sizeof(kMagicAndVersion));
    store32(image + kCountOffset, static_cast<uint32_t>(rows));
    store64(image + kTotalSizeOffset, total);
    store64(image + kNextNodeOffset, issued.first);
    store64(image + kNextEdgeOffset, issued.second);

    sections.push_back(blocks);
    unsigned char* row = image + kHeaderBytes;
    uint64_t first_block = 0;
    for (const Pending& s : sections) {
        const uint64_t length = length_of(s);
        unsigned char* body = image + s.offset;
        uint64_t hash = 0;
        if (s.kind == Kind::Blocks) {
            hash = hash_bytes(body, static_cast<size_t>(length));
        } else {
            if (s.data != nullptr && length > 0) {
                std::memcpy(body, s.data, static_cast<size_t>(length));
            } else { // ids that follow each other, or an empty section
                for (uint64_t i = 0; i < s.count; ++i)
                    store64(body + 8 * i, s.first_id + i);
            }
            hash = hash_section(body, length, image + blocks.offset + 8 * first_block);
            first_block += blocks_of(length);
        }
        store32(row + kRowKind, static_cast<uint32_t>(s.kind));
        store32(row + kRowFlags, kRequired);
        store64(row + kRowOffset, s.offset);
        store64(row + kRowLength, length);
        store32(row + kRowElemSize, elem_size_of(static_cast<uint32_t>(s.kind)));
        store64(row + kRowCount, s.count);
        store64(row + kRowHash, hash);
        row += kRowBytes;
    }
    store64(image + kTableHashOffset, hash_bytes(image + kHeaderBytes, rows * kRowBytes));
    store64(image + kHeaderHashOffset, hash_bytes(image, kHeaderHashOffset));
    return out;
}

} // namespace graph_lite::internal
