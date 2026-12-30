#include "cache/proven_refs_codec.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/column_codec.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::cache {

std::string encode_proven_refs(const std::vector<indexer::RecordPtr>& records) {
    ByteWriter w;
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        const auto& rows = records[i]->resolved.proven_refs;
        if (rows.empty()) {
            continue;
        }
        // Of 8 bytes both: such a column has the steps from one number to the next.
        std::vector<std::uint64_t> references;
        std::vector<std::uint64_t> nodes;
        std::ranges::transform(rows, std::back_inserter(references),
                               &indexer::ProvenRef::reference);
        std::ranges::transform(rows, std::back_inserter(nodes), &indexer::ProvenRef::node);
        w.varint(i);
        columns::put_column(w, references);
        columns::put_column(w, nodes);
    }
    return w.take();
}

std::map<std::uint32_t, std::vector<indexer::ProvenRef>>
decode_proven_refs(std::string_view bytes, std::uint32_t records, std::uint64_t node_end) {
    ByteReader r(bytes, "PROVEN_REFS");
    std::map<std::uint32_t, std::vector<indexer::ProvenRef>> out;
    while (!r.done()) {
        const auto record = r.varint();
        if (record >= records || (!out.empty() && record <= out.rbegin()->first)) {
            r.fail("invalid record ordinal");
        }
        const auto references = columns::get_column<std::uint64_t>(r);
        const auto nodes = columns::get_column<std::uint64_t>(r);
        if (references.empty() || references.size() != nodes.size() ||
            !std::ranges::is_sorted(references) || references.back() > 0xffffffffULL ||
            std::ranges::any_of(nodes, [&](std::uint64_t node) { return node >= node_end; })) {
            r.fail("unordered references, or an invalid node");
        }
        auto& rows = out[static_cast<std::uint32_t>(record)];
        rows.reserve(references.size());
        for (std::size_t i = 0; i < references.size(); ++i) {
            rows.push_back({static_cast<std::uint32_t>(references[i]), nodes[i]});
        }
    }
    return out;
}

std::string encode_trusted_refs(const std::vector<indexer::RecordPtr>& records) {
    ByteWriter w;
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        const auto& rows = records[i]->resolved.trusted_refs;
        if (!rows.empty()) {
            w.varint(i);
            columns::put_column(w, std::vector<std::uint64_t>(rows.begin(), rows.end()));
        }
    }
    return w.take();
}

std::map<std::uint32_t, std::vector<std::uint32_t>> decode_trusted_refs(std::string_view bytes,
                                                                        std::uint32_t records) {
    ByteReader r(bytes, "TRUSTED_REFS");
    std::map<std::uint32_t, std::vector<std::uint32_t>> out;
    while (!r.done()) {
        const auto record = r.varint();
        if (record >= records || (!out.empty() && record <= out.rbegin()->first)) {
            r.fail("invalid record ordinal");
        }
        const auto references = columns::get_column<std::uint64_t>(r);
        if (references.empty() || !std::ranges::is_sorted(references) ||
            references.back() > 0xffffffffULL) {
            r.fail("unordered references");
        }
        auto& rows = out[static_cast<std::uint32_t>(record)];
        std::ranges::transform(references, std::back_inserter(rows), [](std::uint64_t reference) {
            return static_cast<std::uint32_t>(reference);
        });
    }
    return out;
}

} // namespace ulsp::cache
