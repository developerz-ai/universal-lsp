// Persistence reader. The rule is simple and is enforced by the order of checks here:
// nothing is added to a graph until every byte has been validated, including
// the trailing file hash. A failure therefore cannot return a partial graph.
#include "persistence.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace graph_lite::internal {
namespace {

uint16_t get16(const std::vector<unsigned char>& bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset]) | static_cast<uint16_t>(bytes[offset + 1] << 8);
}

uint32_t get32(const std::vector<unsigned char>& bytes, size_t offset) {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= static_cast<uint32_t>(bytes[offset + i]) << (8 * i);
    return value;
}

uint64_t get64(const std::vector<unsigned char>& bytes, size_t offset) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= static_cast<uint64_t>(bytes[offset + i]) << (8 * i);
    return value;
}

bool region_fits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

struct PendingProperty {
    unsigned char owner_kind;
    unsigned char value_kind;
    uint64_t owner_id;
    uint32_t key_offset;
    uint64_t value_slot;
};

graph_lite_status fail(graph_lite_status status, uint64_t offset, uint64_t* error_offset,
                       uint64_t file_size) {
    if (error_offset)
        *error_offset = status == GRAPH_LITE_OK ? file_size : offset;
    return status;
}

} // namespace

graph_lite_status decode(const std::vector<unsigned char>& bytes, graph_lite_graph** out,
                         uint64_t* error_offset) {
    const uint64_t size = bytes.size();
    if (error_offset)
        *error_offset = size;

    // 1. Magic, namespace and VERSION, before any count or array is touched.
    // This is what makes a newer file safe to refuse.
    if (size < kVersionOffset + 2)
        return fail(GRAPH_LITE_ERR_CORRUPT, size, error_offset, size);
    const unsigned char magic[4] = {'G', 'L', 'G', 'F'};
    for (unsigned i = 0; i < 4; ++i) {
        if (bytes[kMagicOffset + i] != magic[i])
            return fail(GRAPH_LITE_ERR_CORRUPT, kMagicOffset + i, error_offset, size);
        if (bytes[kNamespaceOffset + i] != magic[i])
            return fail(GRAPH_LITE_ERR_CORRUPT, kNamespaceOffset + i, error_offset, size);
    }
    const uint16_t version = get16(bytes, kVersionOffset);
    if (version != kFormatVersion)
        return fail(GRAPH_LITE_ERR_VERSION_MISMATCH, kVersionOffset, error_offset, size);

    if (size < kMinFileBytes)
        return fail(GRAPH_LITE_ERR_CORRUPT, size, error_offset, size);

    const uint16_t flags = get16(bytes, kFlagsOffset);
    if ((flags & ~kChecksumFlag) != 0)
        return fail(GRAPH_LITE_ERR_CORRUPT, kFlagsOffset, error_offset, size);
    if ((flags & kChecksumFlag) == 0)
        return fail(GRAPH_LITE_ERR_CORRUPT, kFlagsOffset, error_offset, size);
    for (size_t offset = kReservedOffset; offset < kReservedOffset + 4; ++offset)
        if (bytes[offset] != 0)
            return fail(GRAPH_LITE_ERR_CORRUPT, offset, error_offset, size);

    if (get64(bytes, kHeaderHashOffset) != hash_bytes(bytes.data(), kHeaderHashOffset))
        return fail(GRAPH_LITE_ERR_CORRUPT, kHeaderHashOffset, error_offset, size);
    if (get64(bytes, kTotalSizeOffset) != size)
        return fail(GRAPH_LITE_ERR_CORRUPT,
                    get64(bytes, kTotalSizeOffset) > size ? size : kTotalSizeOffset, error_offset,
                    size);

    const uint64_t node_count = get64(bytes, kNodeCountOffset);
    const uint64_t edge_count = get64(bytes, kEdgeCountOffset);
    const uint64_t property_count = get64(bytes, kPropertyCountOffset);
    const uint64_t string_bytes = get64(bytes, kStringBytesOffset);

    if (node_count > (size - kHeaderBytes) / kNodeRecordBytes)
        return fail(GRAPH_LITE_ERR_CORRUPT, kNodeCountOffset, error_offset, size);
    uint64_t cursor = kHeaderBytes + node_count * kNodeRecordBytes;
    if (edge_count > (size - cursor) / kEdgeRecordBytes)
        return fail(GRAPH_LITE_ERR_CORRUPT, kEdgeCountOffset, error_offset, size);
    cursor += edge_count * kEdgeRecordBytes;
    if (property_count > (size - cursor) / kPropertyRecordBytes)
        return fail(GRAPH_LITE_ERR_CORRUPT, kPropertyCountOffset, error_offset, size);
    cursor += property_count * kPropertyRecordBytes;
    const uint64_t pool_base = cursor;
    if (!region_fits(pool_base, string_bytes, size - kFooterBytes))
        return fail(GRAPH_LITE_ERR_CORRUPT, kStringBytesOffset, error_offset, size);
    const uint64_t body_end = pool_base + string_bytes;
    if (body_end != size - kFooterBytes)
        return fail(GRAPH_LITE_ERR_CORRUPT, kStringBytesOffset, error_offset, size);

    // Each section carries an FNV-1a hash in the footer. A single-byte
    // mutation is located by reversing the hash and comparing prefix states.
    {
        uint64_t section = kHeaderBytes;
        uint64_t hash_offset = size - kFooterBytes + 16;
        for (const uint64_t length : {node_count * kNodeRecordBytes, edge_count * kEdgeRecordBytes,
                                      property_count * kPropertyRecordBytes, string_bytes}) {
            const uint64_t expected = get64(bytes, hash_offset);
            uint64_t observed = hash_bytes(bytes.data() + section, length);
            if (observed != expected) {
                constexpr uint64_t inverse = 14886173955864302971ULL;
                uint64_t state = expected;
                for (uint64_t i = length; i-- > 0;) {
                    observed = (observed * inverse) ^ bytes[section + i];
                    const uint64_t candidate = observed ^ (state * inverse);
                    if (candidate <= 255 && candidate != bytes[section + i])
                        return fail(GRAPH_LITE_ERR_CORRUPT, section + i, error_offset, size);
                    state = (state * inverse) ^ bytes[section + i];
                }
                return fail(GRAPH_LITE_ERR_CORRUPT, section, error_offset, size);
            }
            section += length;
            hash_offset += 8;
        }
    }
    std::vector<PendingProperty> pending;
    pending.reserve(static_cast<size_t>(property_count));
    uint64_t next_string = pool_base;
    uint64_t previous_node = 0;
    for (uint64_t i = 0; i < node_count; ++i) {
        const uint64_t offset = kHeaderBytes + i * kNodeRecordBytes;
        const uint64_t id = get64(bytes, offset);
        if (id == 0 || (i > 0 && id <= previous_node))
            return fail(GRAPH_LITE_ERR_CORRUPT, offset, error_offset, size);
        previous_node = id;
    }
    std::vector<uint64_t> node_ids;
    node_ids.reserve(static_cast<size_t>(node_count));
    for (uint64_t i = 0; i < node_count; ++i)
        node_ids.push_back(get64(bytes, kHeaderBytes + i * kNodeRecordBytes));
    uint64_t previous_edge = 0;
    for (uint64_t i = 0; i < edge_count; ++i) {
        const uint64_t offset = kHeaderBytes + node_count * kNodeRecordBytes + i * kEdgeRecordBytes;
        const uint64_t id = get64(bytes, offset);
        const uint64_t from = get64(bytes, offset + 8);
        const uint64_t to = get64(bytes, offset + 16);
        if (id == 0 || (i > 0 && id <= previous_edge))
            return fail(GRAPH_LITE_ERR_CORRUPT, offset, error_offset, size);
        if (!std::binary_search(node_ids.begin(), node_ids.end(), from))
            return fail(GRAPH_LITE_ERR_CORRUPT, offset + 8, error_offset, size);
        if (!std::binary_search(node_ids.begin(), node_ids.end(), to))
            return fail(GRAPH_LITE_ERR_CORRUPT, offset + 16, error_offset, size);
        previous_edge = id;
    }
    for (uint64_t i = 0; i < property_count; ++i) {
        const size_t offset =
            static_cast<size_t>(kHeaderBytes + node_count * kNodeRecordBytes +
                                edge_count * kEdgeRecordBytes + i * kPropertyRecordBytes);
        pending.push_back({bytes[offset], bytes[offset + 1], get64(bytes, offset + 2),
                           get32(bytes, offset + 10), get64(bytes, offset + 18)});
        const unsigned char kind = bytes[offset];
        const unsigned char value_kind = bytes[offset + 1];
        if (kind > 1)
            return fail(GRAPH_LITE_ERR_CORRUPT, offset, error_offset, size);
        if (value_kind > 3)
            return fail(GRAPH_LITE_ERR_CORRUPT, offset + 1, error_offset, size);
        if (value_kind == 2 && pending.back().value_slot > 1)
            return fail(GRAPH_LITE_ERR_CORRUPT, offset + 18, error_offset, size);
        for (unsigned reserved = 14; reserved < 18; ++reserved)
            if (bytes[offset + reserved] != 0)
                return fail(GRAPH_LITE_ERR_CORRUPT, offset + reserved, error_offset, size);
        // Check the full 64-bit slot: the value is later used as the pool
        // offset itself, so truncating here would hide high garbage bits.
        const uint64_t offsets[2] = {pending.back().key_offset, pending.back().value_slot};
        for (unsigned slot = 0; slot < 2; ++slot) {
            if (slot == 1 && value_kind != 3)
                continue;
            const uint64_t string_offset = offsets[slot];
            if (string_offset > std::numeric_limits<uint32_t>::max() || string_offset < pool_base ||
                string_offset >= pool_base + string_bytes)
                return fail(GRAPH_LITE_ERR_CORRUPT, offset + (slot == 0 ? 10 : 18), error_offset,
                            size);
            if (string_offset != next_string)
                return fail(GRAPH_LITE_ERR_CORRUPT, offset + (slot == 0 ? 10 : 18), error_offset,
                            size);
            while (next_string < pool_base + string_bytes && bytes[next_string] != 0)
                ++next_string;
            if (next_string == pool_base + string_bytes)
                return fail(GRAPH_LITE_ERR_CORRUPT, next_string, error_offset, size);
            ++next_string;
        }
    }
    if (next_string != pool_base + string_bytes)
        return fail(GRAPH_LITE_ERR_CORRUPT, next_string, error_offset, size);

    const uint64_t next_node = get64(bytes, size - kFooterBytes);
    const uint64_t next_edge = get64(bytes, size - kFooterBytes + 8);
    if (next_node == 0 || next_node <= previous_node)
        return fail(GRAPH_LITE_ERR_CORRUPT, size - kFooterBytes, error_offset, size);
    if (next_edge == 0 || next_edge <= previous_edge)
        return fail(GRAPH_LITE_ERR_CORRUPT, size - kFooterBytes + 8, error_offset, size);
    if (get64(bytes, size - 8) != hash_bytes(bytes.data(), size - 8))
        return fail(GRAPH_LITE_ERR_CORRUPT, size - 8, error_offset, size);

    // Every byte is verified. Build the graph; nothing is published unless all
    // of this succeeds.
    graph_lite_graph* raw = nullptr;
    const graph_lite_status created = graph_lite_graph_create(&raw);
    if (created != GRAPH_LITE_OK)
        return fail(created, 0, error_offset, size);
    // Owns the graph until it is published: a refusal or a throw below
    // destroys it, never leaks it.
    std::unique_ptr<graph_lite_graph, void (*)(graph_lite_graph*)> graph(raw,
                                                                         graph_lite_graph_destroy);

    for (uint64_t i = 0; i < node_count; ++i) {
        const size_t offset = kHeaderBytes + i * kNodeRecordBytes;
        graph->maybe_compact();
        if (graph->store.restore_node(get64(bytes, offset), get64(bytes, offset + 8)) !=
            GRAPH_LITE_OK)
            return fail(GRAPH_LITE_ERR_CORRUPT, offset, error_offset, size);
    }
    for (uint64_t i = 0; i < edge_count; ++i) {
        const size_t offset = kHeaderBytes + node_count * kNodeRecordBytes + i * kEdgeRecordBytes;
        graph->maybe_compact();
        if (graph->store.restore_edge(get64(bytes, offset), get64(bytes, offset + 8),
                                      get64(bytes, offset + 16),
                                      get64(bytes, offset + 24)) != GRAPH_LITE_OK)
            return fail(GRAPH_LITE_ERR_CORRUPT, offset, error_offset, size);
    }
    // One frozen base for the whole file, so a loaded graph reads at CSR speed
    // and owner slots are final before the properties land.
    graph->compact();
    for (const auto& record : pending) {
        const char* key = reinterpret_cast<const char*>(bytes.data() + record.key_offset);
        const graph_lite_kind kind = record.owner_kind == 0 ? GRAPH_LITE_NODE : GRAPH_LITE_EDGE;
        graph_lite_status status = GRAPH_LITE_OK;
        if (record.value_kind == 0) {
            int64_t value = 0;
            std::memcpy(&value, &record.value_slot, sizeof(value));
            status = graph_lite_set_int(graph.get(), kind, record.owner_id, key, value);
        } else if (record.value_kind == 1) {
            double value = 0;
            std::memcpy(&value, &record.value_slot, sizeof(value));
            status = graph_lite_set_double(graph.get(), kind, record.owner_id, key, value);
        } else if (record.value_kind == 2) {
            status = graph_lite_set_bool(graph.get(), kind, record.owner_id, key,
                                         record.value_slot != 0);
        } else {
            status =
                graph_lite_set_string(graph.get(), kind, record.owner_id, key,
                                      reinterpret_cast<const char*>(
                                          bytes.data() + static_cast<size_t>(record.value_slot)));
        }
        if (status != GRAPH_LITE_OK)
            return fail(status, record.key_offset, error_offset, size);
    }

    graph->store.reserve_ids(next_node, next_edge);
    *out = graph.release(); // published: nothing below can fail
    return fail(GRAPH_LITE_OK, 0, error_offset, size);
}

} // namespace graph_lite::internal
