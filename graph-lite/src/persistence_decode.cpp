// The structural half of a load. verify_layout has proven the bytes are the
// bytes the writer hashed; this proves they describe a graph the store can
// read without an out-of-range index or a wrong answer — a crafted file with
// valid checksums gets no further than a damaged one. Only then does the base
// segment point into the image. Nothing is published until every check
// passed: a failure cannot return a partial graph.
#include "huge_pages.hpp"
#include "persistence.hpp"
#include "persistence_edge_ends.hpp"
#include "prefetch.hpp"
#include "store.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace graph_lite::internal {
namespace {

// Strings offset -> the handle loaded for it. acquire() returns one more
// reference to that handle, reading the text only the first time.
class StringHandles {
public:
    uint64_t acquire(PropertyStore& properties, uint64_t offset, const char* text) {
        if (const auto it = by_offset_.find(offset); it != by_offset_.end()) {
            properties.retain_text(it->second);
            return it->second;
        }
        const uint64_t handle = properties.acquire_text(text);
        try {
            by_offset_.emplace(offset, handle);
        } catch (...) {
            properties.release_text(handle);
            throw;
        }
        return handle;
    }

private:
    std::unordered_map<uint64_t, uint64_t> by_offset_;
};

// Key offset -> what a record needs of its key, resolved once per distinct
// offset: its rank among the distinct key strings (equal strings, equal rank)
// for the ordering check, and its interned id. Comparing ranks keeps the
// ordering check O(1) per record, however long keys or their common prefixes.
struct KeyInfo {
    uint32_t rank = 0;
    uint32_t id = kNoIndex; // interned on first use
};

class Decoder {
public:
    Decoder(std::span<const unsigned char> bytes, const Layout& layout, uint64_t* error_offset)
        : bytes_(bytes), layout_(layout), error_offset_(error_offset) {
        // Found once: a string starting below the byte after the section's
        // last NUL is terminated inside it, and none at or above it is. So
        // text() is O(1) however often a string is referenced.
        const Section& strings = at(Kind::Strings);
        const unsigned char* begin = bytes_.data() + strings.offset;
        for (uint64_t end = strings.length; end > 0; --end)
            if (begin[end - 1] == 0) {
                terminated_below_ = end;
                break;
            }
    }

    // Every count, index, order and cross-array invariant of the base.
    graph_lite_status check_base();
    // Tag tables, rank bitmaps and the base, ready to adopt.
    graph_lite_status build(std::shared_ptr<const void> keepalive, Compaction* out);
    graph_lite_status load_properties(graph_lite_graph* graph);

private:
    // Ranks every well-formed key offset the records use (bad ones are left
    // for the record pass to refuse, in record order).
    std::unordered_map<uint64_t, KeyInfo> rank_keys() const;

    // An offset names a whole string: in range, terminated, and at a string's
    // first byte. Keys and string values both must: a value pointing into the
    // middle of a string would let a small image expand on every resave.
    [[nodiscard]] bool starts_string(uint64_t offset) const noexcept {
        const Section& strings = at(Kind::Strings);
        return offset < terminated_below_ &&
               (offset == 0 || bytes_[static_cast<size_t>(strings.offset + offset - 1)] == 0);
    }

public:
private:
    graph_lite_status corrupt(uint64_t offset) {
        if (error_offset_)
            *error_offset_ = offset;
        return GRAPH_LITE_ERR_CORRUPT;
    }

    [[nodiscard]] const Section& at(Kind kind) const {
        return layout_.known[static_cast<uint32_t>(kind)];
    }

    // The section as a typed array. Alignment is the writer's placement rule,
    // re-proven by verify_layout; the image itself is 64-byte aligned.
    template <typename T>
    [[nodiscard]] std::span<const T> array(Kind kind) const {
        const Section& s = at(kind);
        return {reinterpret_cast<const T*>(bytes_.data() + s.offset), static_cast<size_t>(s.count)};
    }

    // File offset of element i of a section.
    [[nodiscard]] uint64_t where(Kind kind, uint64_t i) const {
        return at(kind).offset + i * elem_size_of(static_cast<uint32_t>(kind));
    }

    graph_lite_status expect_count(Kind kind, uint64_t count) {
        return at(kind).count == count ? GRAPH_LITE_OK : corrupt(at(kind).row + kRowCount);
    }

    graph_lite_status ascending_ids(Kind kind, uint64_t next, size_t next_offset);
    graph_lite_status below(Kind kind, uint64_t limit);
    graph_lite_status first_use_order(Kind codes, Kind values);

    graph_lite_status adjacency(Kind off, Kind nbr, Kind edge, const EdgeEnds& ends);
    graph_lite_status postings(Kind off, Kind members, Kind codes, uint64_t buckets);
    graph_lite_status tag_table(Kind kind, TagTable* table);
    graph_lite_status text(uint64_t offset, size_t field, const char** out);

    std::span<const unsigned char> bytes_;
    const Layout& layout_;
    uint64_t* error_offset_;
    uint64_t terminated_below_ = 0; // strings offsets below this end in NUL
};

#define GRAPH_LITE_CHECK(expr)                                                                     \
    do {                                                                                           \
        if (const graph_lite_status status_ = (expr); status_ != GRAPH_LITE_OK)                    \
            return status_;                                                                        \
    } while (0)

// The array checks below run on every load over every element, so each first
// decides with a branch-free scan the compiler vectorizes, and only a file
// that fails goes back for the first offending element.
graph_lite_status Decoder::ascending_ids(Kind kind, uint64_t next, size_t next_offset) {
    const std::span<const uint64_t> ids = array<uint64_t>(kind);
    if (ids.empty())
        return next > 0 ? GRAPH_LITE_OK : corrupt(next_offset);
    bool descends = ids[0] == 0; // 0 is never an id; ascending, no duplicates
    for (size_t i = 1; i < ids.size(); ++i)
        descends |= ids[i] <= ids[i - 1];
    if (descends)
        for (size_t i = 0; i < ids.size(); ++i)
            if (ids[i] <= (i == 0 ? 0 : ids[i - 1]))
                return corrupt(where(kind, i));
    return next > ids.back() ? GRAPH_LITE_OK : corrupt(next_offset);
}

// Tag codes are numbered in order of first use, entity by entity, and every
// code is used — what compaction produces. Any other numbering describes the
// same graph but would save back to different bytes, so it is refused: one
// image per logical graph.
graph_lite_status Decoder::first_use_order(Kind codes, Kind values) {
    const std::span<const uint32_t> code = array<uint32_t>(codes);
    uint64_t next = 0;
    for (size_t i = 0; i < code.size(); ++i) {
        if (code[i] == next)
            ++next;
        else if (code[i] > next)
            return corrupt(where(codes, i));
    }
    return next == at(values).count ? GRAPH_LITE_OK : corrupt(at(values).row + kRowCount);
}

graph_lite_status Decoder::below(Kind kind, uint64_t limit) {
    const std::span<const uint32_t> values = array<uint32_t>(kind);
    uint32_t highest = 0;
    for (const uint32_t value : values)
        highest = std::max(highest, value);
    if (values.empty() || highest < limit)
        return GRAPH_LITE_OK;
    for (size_t i = 0;; ++i)
        if (values[i] >= limit)
            return corrupt(where(kind, i));
}

// A CSR direction is exactly the counting sort of the edges by owner: offsets
// start at 0, never decrease and end at E; each slice lists edges owned by its
// node in strictly ascending order with the matching neighbor. Every edge then
// appears at most once, and E entries means exactly once.
//
// The owner and the other end of a listed edge are read at an edge that is
// anywhere, for every entry of both directions: most of a load's time when
// each waits for memory in the image's two arrays. The load's copy holds both
// side by side, so an entry costs one such read, and the entries lie back to
// back, so the one kAhead on is asked for here.
graph_lite_status Decoder::adjacency(Kind off, Kind nbr, Kind edge, const EdgeEnds& ends) {
    constexpr uint64_t kAhead = 48;
    const auto offsets = array<uint64_t>(off);
    const auto neighbors = array<uint32_t>(nbr);
    const auto edges = array<uint32_t>(edge);
    if (offsets.empty())
        return GRAPH_LITE_OK; // no nodes, so no edges (counts checked)
    if (offsets[0] != 0)
        return corrupt(where(off, 0));
    for (size_t node = 0; node + 1 < offsets.size(); ++node) {
        const uint64_t begin = offsets[node];
        const uint64_t end = offsets[node + 1];
        if (end < begin || end > edges.size())
            return corrupt(where(off, node + 1));
        for (uint64_t p = begin; p < end; ++p) {
            // Unchecked yet: a hint must stay in range.
            if (p + kAhead < edges.size() && edges[p + kAhead] < ends.size())
                ends.expect(edges[p + kAhead]);
            const uint32_t e = edges[p];
            if (e >= ends.size() || ends.owner_of(e) != node || (p > begin && e <= edges[p - 1]))
                return corrupt(where(edge, p));
            if (neighbors[p] != ends.other_of(e))
                return corrupt(where(nbr, p));
        }
    }
    if (offsets.back() != edges.size())
        return corrupt(where(off, offsets.size() - 1));
    return GRAPH_LITE_OK;
}

// Same shape keyed by tag code: bucket c lists, ascending, the entities whose
// code is c.
graph_lite_status Decoder::postings(Kind off, Kind members, Kind codes, uint64_t buckets) {
    const auto offsets = array<uint64_t>(off);
    const auto list = array<uint32_t>(members);
    const auto code_of = array<uint32_t>(codes);
    if (offsets[0] != 0)
        return corrupt(where(off, 0));
    for (uint64_t code = 0; code < buckets; ++code) {
        const uint64_t begin = offsets[code];
        const uint64_t end = offsets[code + 1];
        if (end < begin || end > list.size())
            return corrupt(where(off, code + 1));
        for (uint64_t p = begin; p < end; ++p) {
            const uint32_t m = list[p];
            if (m >= code_of.size() || code_of[m] != code || (p > begin && m <= list[p - 1]))
                return corrupt(where(members, p));
        }
    }
    if (offsets[buckets] != list.size())
        return corrupt(where(off, buckets));
    return GRAPH_LITE_OK;
}

graph_lite_status Decoder::check_base() {
    const uint64_t nodes = at(Kind::NodeIds).count;
    const uint64_t edges = at(Kind::EdgeIds).count;
    const uint64_t node_codes = at(Kind::NodeTagValues).count;
    const uint64_t edge_codes = at(Kind::EdgeTagValues).count;
    if (nodes > kMaxSlots)
        return corrupt(at(Kind::NodeIds).row + kRowCount);
    if (edges > kMaxSlots)
        return corrupt(at(Kind::EdgeIds).row + kRowCount);
    if (node_codes >= kNoIndex)
        return corrupt(at(Kind::NodeTagValues).row + kRowCount);
    if (edge_codes >= kNoIndex)
        return corrupt(at(Kind::EdgeTagValues).row + kRowCount);
    for (const Kind kind : {Kind::NodeTags, Kind::NodePostingMembers})
        GRAPH_LITE_CHECK(expect_count(kind, nodes));
    for (const Kind kind : {Kind::EdgeFrom, Kind::EdgeTo, Kind::EdgeTags, Kind::OutNbr,
                            Kind::OutEdge, Kind::InNbr, Kind::InEdge, Kind::EdgePostingMembers})
        GRAPH_LITE_CHECK(expect_count(kind, edges));
    for (const Kind kind : {Kind::OutOff, Kind::InOff})
        GRAPH_LITE_CHECK(expect_count(kind, nodes == 0 ? 0 : nodes + 1));
    GRAPH_LITE_CHECK(expect_count(Kind::NodePostingOff, node_codes + 1));
    GRAPH_LITE_CHECK(expect_count(Kind::EdgePostingOff, edge_codes + 1));

    GRAPH_LITE_CHECK(ascending_ids(Kind::NodeIds, layout_.next_node, kNextNodeOffset));
    GRAPH_LITE_CHECK(ascending_ids(Kind::EdgeIds, layout_.next_edge, kNextEdgeOffset));
    GRAPH_LITE_CHECK(below(Kind::NodeTags, node_codes));
    GRAPH_LITE_CHECK(below(Kind::EdgeTags, edge_codes));
    GRAPH_LITE_CHECK(first_use_order(Kind::NodeTags, Kind::NodeTagValues));
    GRAPH_LITE_CHECK(first_use_order(Kind::EdgeTags, Kind::EdgeTagValues));
    GRAPH_LITE_CHECK(below(Kind::EdgeFrom, nodes));
    GRAPH_LITE_CHECK(below(Kind::EdgeTo, nodes));
    // Both ends of every edge, side by side in memory of the load's own: 8
    // bytes an edge until the two directions are checked, then released. It
    // buys speed only: a load whose copy would pass kEdgeEndCopyLimit, or that
    // is refused it, checks against the image's own arrays, as slowly as that
    // is, and never fails for want of it.
    const auto from = array<uint32_t>(Kind::EdgeFrom);
    const auto to = array<uint32_t>(Kind::EdgeTo);
    const bool copied = from.size() <= kEdgeEndCopyLimit / sizeof(Ends);
    const std::unique_ptr<Ends[]> ends(copied ? new (std::nothrow) Ends[from.size()] : nullptr);
    if (ends) {
        advise_huge(ends.get(), from.size() * sizeof(Ends));
        for (size_t e = 0; e < from.size(); ++e)
            ends[e] = Ends{{from[e], to[e]}};
    }
    GRAPH_LITE_CHECK(
        adjacency(Kind::OutOff, Kind::OutNbr, Kind::OutEdge, {ends.get(), from, to, 0}));
    GRAPH_LITE_CHECK(adjacency(Kind::InOff, Kind::InNbr, Kind::InEdge, {ends.get(), to, from, 1}));
    GRAPH_LITE_CHECK(
        postings(Kind::NodePostingOff, Kind::NodePostingMembers, Kind::NodeTags, node_codes));
    GRAPH_LITE_CHECK(
        postings(Kind::EdgePostingOff, Kind::EdgePostingMembers, Kind::EdgeTags, edge_codes));
    return GRAPH_LITE_OK;
}

// Code c is the c-th value; a repeated value would make two codes one tag.
graph_lite_status Decoder::tag_table(Kind kind, TagTable* table) {
    const auto values = array<uint64_t>(kind);
    for (size_t code = 0; code < values.size(); ++code) {
        if (table->find(values[code]) != kNoIndex)
            return corrupt(where(kind, code));
        (void)table->intern(values[code]);
    }
    return GRAPH_LITE_OK;
}

graph_lite_status Decoder::build(std::shared_ptr<const void> keepalive, Compaction* out) {
    BaseSegment base;
    base.node_ids = array<uint64_t>(Kind::NodeIds);
    base.node_tags = array<uint32_t>(Kind::NodeTags);
    base.out_off = array<uint64_t>(Kind::OutOff);
    base.in_off = array<uint64_t>(Kind::InOff);
    base.out_nbr = array<uint32_t>(Kind::OutNbr);
    base.out_edge = array<uint32_t>(Kind::OutEdge);
    base.in_nbr = array<uint32_t>(Kind::InNbr);
    base.in_edge = array<uint32_t>(Kind::InEdge);
    base.edge_ids = array<uint64_t>(Kind::EdgeIds);
    base.edge_from = array<uint32_t>(Kind::EdgeFrom);
    base.edge_to = array<uint32_t>(Kind::EdgeTo);
    base.edge_tags = array<uint32_t>(Kind::EdgeTags);
    base.node_postings = {array<uint64_t>(Kind::NodePostingOff),
                          array<uint32_t>(Kind::NodePostingMembers)};
    base.edge_postings = {array<uint64_t>(Kind::EdgePostingOff),
                          array<uint32_t>(Kind::EdgePostingMembers)};
    base.storage = std::move(keepalive);
    GRAPH_LITE_CHECK(tag_table(Kind::NodeTagValues, &out->node_tags));
    GRAPH_LITE_CHECK(tag_table(Kind::EdgeTagValues, &out->edge_tags));
    out->node_rank = IdRank::build(base.node_ids);
    out->edge_rank = IdRank::build(base.edge_ids);
    out->node_live = LiveBits::all_set(base.node_count());
    out->edge_live = LiveBits::all_set(base.edge_count());
    out->base = std::make_shared<const BaseSegment>(std::move(base));
    return GRAPH_LITE_OK;
}

// A NUL-terminated string starting at `offset` inside the strings section.
graph_lite_status Decoder::text(uint64_t offset, size_t field, const char** out) {
    const Section& strings = at(Kind::Strings);
    if (offset >= terminated_below_)
        return corrupt(field);
    *out = reinterpret_cast<const char*>(bytes_.data() + strings.offset + offset);
    return GRAPH_LITE_OK;
}

// Records are strictly ascending by (owner kind, owner id, key), so an owner
// never holds a key twice, and each names a live owner.
std::unordered_map<uint64_t, KeyInfo> Decoder::rank_keys() const {
    const Section& section = at(Kind::Properties);
    std::vector<uint64_t> offsets;
    for (uint64_t i = 0; i < section.count; ++i) {
        const uint64_t key = load64(bytes_.data() + section.offset + i * kPropertyBytes + 16);
        if (starts_string(key))
            offsets.push_back(key);
    }
    std::sort(offsets.begin(), offsets.end());
    offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
    // Distinct offsets at string starts are distinct strings in memory: the
    // sort compares each byte a bounded number of times.
    const unsigned char* base = bytes_.data() + at(Kind::Strings).offset;
    const auto text_at = [base](uint64_t offset) {
        return reinterpret_cast<const char*>(base + offset);
    };
    std::sort(offsets.begin(), offsets.end(),
              [&](uint64_t a, uint64_t b) { return std::strcmp(text_at(a), text_at(b)) < 0; });
    std::unordered_map<uint64_t, KeyInfo> keys;
    keys.reserve(offsets.size());
    uint32_t rank = 0;
    for (size_t k = 0; k < offsets.size(); ++k) {
        if (k > 0 && std::strcmp(text_at(offsets[k - 1]), text_at(offsets[k])) != 0)
            ++rank;
        keys.emplace(offsets[k], KeyInfo{rank, kNoIndex});
    }
    return keys;
}

graph_lite_status Decoder::load_properties(graph_lite_graph* graph) {
    const Section& section = at(Kind::Properties);
    StringHandles handles;
    std::unordered_map<uint64_t, KeyInfo> keys = rank_keys();
    uint32_t previous_rank = 0;
    unsigned previous_kind = 0;
    uint64_t previous_owner = 0;
    for (uint64_t i = 0; i < section.count; ++i) {
        const uint64_t row = section.offset + i * kPropertyBytes;
        const unsigned char* r = bytes_.data() + row;
        const uint64_t owner_id = load64(r);
        const uint64_t value = load64(r + 8);
        const unsigned kind = r[24];
        const unsigned value_kind = r[25];
        if (kind > GRAPH_LITE_EDGE)
            return corrupt(row + 24);
        if (value_kind > GRAPH_LITE_VALUE_STRING)
            return corrupt(row + 25);
        for (uint64_t pad = 26; pad < kPropertyBytes; ++pad)
            if (r[pad] != 0)
                return corrupt(row + pad);
        const uint64_t key_offset = load64(r + 16);
        if (!starts_string(key_offset))
            return corrupt(row + 16);
        KeyInfo& key = keys.at(key_offset);
        const bool same_owner = i > 0 && kind == previous_kind && owner_id == previous_owner;
        const bool ascending = i == 0 || kind > previous_kind ||
                               (kind == previous_kind && owner_id > previous_owner) ||
                               (same_owner && key.rank > previous_rank);
        if (!ascending)
            return corrupt(row);
        const uint32_t owner = graph->owner_dense(static_cast<graph_lite_kind>(kind), owner_id);
        if (owner == kNoIndex)
            return corrupt(row);
        Cell cell{static_cast<uint8_t>(value_kind), value};
        if (value_kind == GRAPH_LITE_VALUE_STRING) {
            // One read of each distinct string offset: later references
            // share its handle, so a much-referenced long string costs once.
            if (!starts_string(value))
                return corrupt(row + 8);
            const char* string_value = nullptr;
            GRAPH_LITE_CHECK(text(value, row + 8, &string_value));
            cell.payload = handles.acquire(graph->properties, value, string_value);
        }
        if (value_kind == GRAPH_LITE_VALUE_BOOL && value > 1)
            return corrupt(row + 8);
        if (key.id == kNoIndex) {
            const char* name = nullptr;
            GRAPH_LITE_CHECK(text(key_offset, row + 16, &name));
            key.id = graph->properties.intern_key(name);
        }
        graph->properties.set_acquired(
            kind, owner, graph->owner_slots(static_cast<graph_lite_kind>(kind)), key.id, cell);
        previous_rank = key.rank;
        previous_kind = kind;
        previous_owner = owner_id;
    }
    return GRAPH_LITE_OK;
}

} // namespace

graph_lite_status decode(std::span<const unsigned char> bytes,
                         std::shared_ptr<const void> keepalive, graph_lite_graph** out,
                         uint64_t* error_offset, std::vector<Section>* unused) {
    Layout layout;
    GRAPH_LITE_CHECK(verify_layout(bytes, &layout, error_offset));
    Decoder decoder(bytes, layout, error_offset);
    GRAPH_LITE_CHECK(decoder.check_base());
    Compaction loaded;
    GRAPH_LITE_CHECK(decoder.build(std::move(keepalive), &loaded));

    graph_lite_graph* raw = nullptr;
    GRAPH_LITE_CHECK(graph_lite_graph_create(&raw));
    // Owns the graph until it is published: a refusal or a throw below
    // destroys it, never leaks it.
    std::unique_ptr<graph_lite_graph, void (*)(graph_lite_graph*)> graph(raw,
                                                                         graph_lite_graph_destroy);
    graph->store.adopt_loaded(std::move(loaded), layout.next_node, layout.next_edge);
    GRAPH_LITE_CHECK(decoder.load_properties(graph.get()));
    // The records landed one write each; settle them into the rebuilt layout
    // (sorted runs, density re-decided) a long-lived graph would converge to.
    graph->properties.adopt(
        graph->properties.remapped({}, graph->store.node_slots(), {}, graph->store.edge_slots()));

    if (unused) {
        for (const Kind kind : {Kind::NodeTagValues, Kind::EdgeTagValues, Kind::Properties,
                                Kind::Strings, Kind::Blocks})
            unused->push_back(layout.known[static_cast<uint32_t>(kind)]);
        unused->insert(unused->end(), layout.skipped.begin(), layout.skipped.end());
    }
    if (error_offset)
        *error_offset = bytes.size();
    *out = graph.release(); // published: nothing below can fail
    return GRAPH_LITE_OK;
}

} // namespace graph_lite::internal
