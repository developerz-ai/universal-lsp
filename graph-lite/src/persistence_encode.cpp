// v1 writer. Builds the whole image in memory, then hands it to the atomic
// replacement helper. Every integer write is explicit little-endian: no struct
// is memcpy'd to disk, so the layout is identical on every host.
#include "persistence.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace graph_lite::internal {
namespace {

void put16(std::vector<unsigned char>& out, size_t offset, uint16_t value) {
    out[offset] = static_cast<unsigned char>(value & 0xff);
    out[offset + 1] = static_cast<unsigned char>(value >> 8);
}

void put32(std::vector<unsigned char>& out, size_t offset, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        out[offset + i] = static_cast<unsigned char>(value >> (8 * i));
}

void put64(std::vector<unsigned char>& out, size_t offset, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        out[offset + i] = static_cast<unsigned char>(value >> (8 * i));
}

struct PropertyRecord {
    unsigned char owner_kind = 0;
    unsigned char value_kind = 0;
    uint64_t owner_id = 0;
    std::string key;
    uint64_t integer = 0;     // double bits or boolean; unused for strings
    uint64_t key_offset = 0;  // absolute file offset into the string pool
    uint64_t text_offset = 0; // absolute file offset, string values only
    std::string text;         // string values only
};

// Deterministic ordering is what makes a golden fixture meaningful: the same
// logical graph always has exactly one byte image, regardless of hash iteration.
std::vector<PropertyRecord> collect_properties(const graph_lite_graph& graph) {
    std::vector<PropertyRecord> records;
    for (unsigned kind = 0; kind < 2; ++kind) {
        const graph_lite_kind owner_kind = kind == 0 ? GRAPH_LITE_NODE : GRAPH_LITE_EDGE;
        for (const auto& [owner, properties] : graph.properties(owner_kind)) {
            for (const auto& property : properties) {
                PropertyRecord record;
                record.owner_kind = static_cast<unsigned char>(kind);
                record.owner_id = owner;
                record.key = property.first;
                if (const auto* num = std::get_if<int64_t>(&property.second)) {
                    record.value_kind = 0;
                    record.integer = static_cast<uint64_t>(*num);
                } else if (const auto* real = std::get_if<double>(&property.second)) {
                    record.value_kind = 1;
                    std::memcpy(&record.integer, real, sizeof(record.integer));
                } else if (const auto* flag = std::get_if<bool>(&property.second)) {
                    record.value_kind = 2;
                    record.integer = *flag ? 1 : 0;
                } else {
                    record.value_kind = 3;
                    record.text = std::get<std::string>(property.second);
                }
                records.push_back(std::move(record));
            }
        }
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

uint64_t add_pool(std::string& pool, const std::string& value) {
    const uint64_t offset = pool.size();
    pool.append(value);
    pool.push_back('\0');
    return offset;
}

} // namespace

std::vector<unsigned char> encode(const graph_lite_graph& graph) {
    std::vector<graph_lite_id> node_ids;
    std::vector<graph_lite_id> edge_ids;
    graph.store.collect_node_ids(node_ids);
    graph.store.collect_edge_ids(edge_ids);
    std::sort(node_ids.begin(), node_ids.end());
    std::sort(edge_ids.begin(), edge_ids.end());
    auto properties = collect_properties(graph);

    // One string pool, appended in record order: key first, then a string
    // value if present. Offsets are absolute file offsets.
    std::string pool;
    const uint64_t pool_base = kHeaderBytes + node_ids.size() * kNodeRecordBytes +
                               edge_ids.size() * kEdgeRecordBytes +
                               properties.size() * kPropertyRecordBytes;
    if (pool_base > kMaxFileBytes - kFooterBytes)
        throw std::length_error("graph-lite: file exceeds load limit");
    for (auto& record : properties) {
        const uint64_t remaining = kMaxFileBytes - kFooterBytes - pool_base - pool.size();
        if (record.key.size() >= remaining ||
            (record.value_kind == 3 && record.text.size() >= remaining - record.key.size() - 1))
            throw std::length_error("graph-lite: file exceeds load limit");
        record.key_offset = checked_string_offset(pool_base, pool.size());
        add_pool(pool, record.key);
        if (record.value_kind == 3)
            record.text_offset = checked_string_offset(pool_base, pool.size());
        if (record.value_kind == 3)
            add_pool(pool, record.text);
    }
    const uint64_t body_end = pool_base + pool.size();
    const uint64_t body_size = body_end - kHeaderBytes;
    if (body_end > (std::numeric_limits<uint64_t>::max() - kFooterBytes) - body_size)
        throw std::length_error("graph-lite: file size overflow");
    const uint64_t total = body_end + kFooterBytes;
    (void)body_size;
    if (total > std::numeric_limits<size_t>::max())
        throw std::length_error("graph-lite: file exceeds address space");

    std::vector<unsigned char> out(static_cast<size_t>(total), 0);
    const unsigned char magic[4] = {'G', 'L', 'G', 'F'};
    std::memcpy(out.data() + kMagicOffset, magic, sizeof(magic));
    std::memcpy(out.data() + kNamespaceOffset, magic, sizeof(magic));
    put16(out, kVersionOffset, kFormatVersion);
    put16(out, kFlagsOffset, kChecksumFlag);
    put64(out, kTotalSizeOffset, total);
    put64(out, kNodeCountOffset, node_ids.size());
    put64(out, kEdgeCountOffset, edge_ids.size());
    put64(out, kPropertyCountOffset, properties.size());
    put64(out, kStringBytesOffset, pool.size());
    put64(out, kHeaderHashOffset, hash_bytes(out.data(), kHeaderHashOffset));

    size_t cursor = kHeaderBytes;
    for (const graph_lite_id id : node_ids) {
        uint64_t tag = 0;
        graph.store.node_type(id, &tag);
        put64(out, cursor, id);
        put64(out, cursor + 8, tag);
        cursor += kNodeRecordBytes;
    }
    for (const graph_lite_id id : edge_ids) {
        graph_lite_id from = 0;
        graph_lite_id to = 0;
        graph_lite_tag tag = 0;
        graph.store.edge_info(id, &from, &to, &tag);
        put64(out, cursor, id);
        put64(out, cursor + 8, from);
        put64(out, cursor + 16, to);
        put64(out, cursor + 24, tag);
        cursor += kEdgeRecordBytes;
    }
    for (const auto& record : properties) {
        out[cursor] = record.owner_kind;
        out[cursor + 1] = record.value_kind;
        put64(out, cursor + 2, record.owner_id);
        put32(out, cursor + 10, static_cast<uint32_t>(record.key_offset));
        // Bytes 14..17 are reserved zero, keeping the u64 value slot aligned.
        put64(out, cursor + 18, record.value_kind == 3 ? record.text_offset : record.integer);
        cursor += kPropertyRecordBytes;
    }
    std::memcpy(out.data() + pool_base, pool.data(), pool.size());
    put64(out, total - kFooterBytes, graph.store.next_node_id());
    put64(out, total - kFooterBytes + 8, graph.store.next_edge_id());
    size_t start = kHeaderBytes;
    size_t hash_offset = static_cast<size_t>(total - kFooterBytes + 16);
    for (const size_t length :
         {node_ids.size() * kNodeRecordBytes, edge_ids.size() * kEdgeRecordBytes,
          properties.size() * kPropertyRecordBytes, pool.size()}) {
        put64(out, hash_offset, hash_bytes(out.data() + start, length));
        start += length;
        hash_offset += 8;
    }
    put64(out, total - 8, hash_bytes(out.data(), total - 8));
    return out;
}

} // namespace graph_lite::internal
