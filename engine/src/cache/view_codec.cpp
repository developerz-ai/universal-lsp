#include "engine/cache/view_codec.hpp"

#include "engine/cache/byte_codec.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <deque>
#include <limits>
#include <numeric>
#include <string>
#include <utility>

namespace ulsp::cache {
namespace {

using analysis::index::SymbolTable;
using indexer::QueryGraph;

enum Section : std::uint8_t {
    strings_offsets = 32,
    strings_blob,
    languages,
    file_rows,
    name_sid,
    qname_sid,
    kind,
    lang,
    file,
    start_byte,
    end_byte,
    start_line,
    end_line,
    parent,
    node_id,
    body_xxh3,
    sig_xxh3,
    doc_sid,
    pr_score,
    flags,
    row_file,
    row_def,
    row_node,
    file_node,
    graph_ids,
    graph_ref_files,
    graph_out,
    graph_in,
    graph_out_edges,
    graph_in_edges,
    graph_ref_rows,
    strings_lengths = 63,
};

template <class T>
std::string_view bytes_of(std::span<const T> v) {
    return {reinterpret_cast<const char*>(v.data()), v.size_bytes()};
}

template <class T>
std::string_view bytes_of(const std::vector<T>& v) {
    return bytes_of(std::span<const T>(v));
}

template <class T>
std::string encode_scalar_column(std::span<const T> values) {
    std::vector<std::uint64_t> bits;
    bits.reserve(values.size());
    for (const auto value : values) {
        if constexpr (std::is_same_v<T, float>) {
            bits.push_back(std::bit_cast<std::uint32_t>(value));
        } else {
            bits.push_back(static_cast<std::uint64_t>(value));
        }
    }
    return core::PackedScalarColumn::encode(bits, sizeof(T));
}

/// A column as one chunk per copy-on-write segment: an edit that appends rows
/// or flips a few values rewrites only the segments it touched.
template <class T>
void add_column(PackWriter& out, std::uint32_t id, const core::PackedCowArray<T>& array) {
    std::deque<std::string> owned;
    std::vector<std::string_view> chunks;
    array.for_each_segment([&](std::span<const T> rows, std::string_view mapped) {
        if (mapped.empty()) {
            owned.push_back(encode_scalar_column(rows));
            mapped = owned.back();
        }
        chunks.push_back(mapped);
    });
    out.add_chunks(id, chunks);
}

/// Bytes as an array of T, zero-copy (chunks are 8-byte aligned).
template <class T>
std::span<const T> array_in(std::string_view bytes, const char* name) {
    if (bytes.size() % sizeof(T) != 0 ||
        reinterpret_cast<std::uintptr_t>(bytes.data()) % alignof(T) != 0) {
        throw CacheRejected("cache::adopt_view", std::string("section ") + name + " holds " +
                                                     std::to_string(bytes.size()) +
                                                     " bytes, not whole aligned elements");
    }
    return {reinterpret_cast<const T*>(bytes.data()), bytes.size() / sizeof(T)};
}

template <class T>
std::span<const T> array_of(const CheckpointFile& f, std::uint32_t id, const char* name) {
    return array_in<T>(f.require(id, name), name);
}

template <class T>
core::PackedCowArray<T> scalar_column(const CheckpointFile& f, std::uint32_t id, const char* name,
                                      const std::shared_ptr<const void>& keep) {
    std::vector<core::PackedScalarColumn> segments;
    try {
        for (const auto chunk : f.chunks(id, name)) {
            segments.push_back(core::PackedScalarColumn::adopt(chunk, sizeof(T)));
        }
        return core::PackedCowArray<T>::adopt_packed_segments(segments, keep);
    } catch (const core::InvariantError& e) {
        throw CacheRejected("cache::adopt_view",
                            std::string("column ") + name + ": " + e.problem());
    }
}

/// In lexical order every prefix precedes its extensions. The reverse
/// traversal uses the already selected representative of an extension.
template <class Contains>
void assign_string_aliases(std::span<const std::uint32_t> sorted,
                           std::span<const std::string_view> strings,
                           std::span<std::uint32_t> representative, Contains contains) {
    if (sorted.empty()) {
        return;
    }
    auto next = sorted.back();
    representative[next] = next;
    for (std::size_t i = sorted.size() - 1; i > 0; --i) {
        const auto sid = sorted[i - 1];
        representative[sid] = contains(strings[next], strings[sid]) ? representative[next] : sid;
        next = sid;
    }
}

void add_strings(PackWriter& out, const core::StringStore& store, std::size_t count) {
    if (const auto mapped = store.mapped_storage(); mapped && mapped->offsets.size() == count) {
        out.add(strings_offsets, bytes_of(mapped->offsets));
        out.add(strings_blob, mapped->blob);
        out.add(strings_lengths, mapped->lengths);
        return;
    }
    using Sid = core::StringStore::Id;
    std::vector<std::string_view> strings;
    std::vector<std::uint64_t> lengths;
    strings.reserve(count);
    lengths.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto text = store.str(static_cast<Sid>(i));
        strings.push_back(text);
        lengths.push_back(text.size());
    }

    std::vector<Sid> order(count);
    std::iota(order.begin(), order.end(), Sid{0});
    std::vector<Sid> prefix(count);
    std::vector<Sid> suffix(count);
    std::ranges::sort(order, [&](Sid a, Sid b) { return strings[a] < strings[b]; });
    assign_string_aliases(order, strings, prefix,
                          [](std::string_view a, std::string_view b) { return a.starts_with(b); });

    std::erase_if(order, [&](Sid sid) { return prefix[sid] != sid; });
    // Reversed lexical order gives the same containment rule for suffixes.
    std::ranges::sort(order, [&](Sid a, Sid b) {
        const auto left = strings[a];
        const auto right = strings[b];
        return std::lexicographical_compare(left.rbegin(), left.rend(), right.rbegin(),
                                            right.rend(), std::char_traits<char>::lt);
    });
    assign_string_aliases(order, strings, suffix,
                          [](std::string_view a, std::string_view b) { return a.ends_with(b); });

    std::vector<std::uint32_t> offsets(count);
    std::string blob;
    for (std::size_t i = 0; i < count; ++i) {
        if (prefix[i] == i && suffix[i] == i) {
            if (strings[i].size() > std::numeric_limits<std::uint32_t>::max() - blob.size()) {
                throw core::InvariantError("cache::add_strings", "VIEW string blob exceeds 4 GiB",
                                           "checkpoint a smaller index");
            }
            offsets[i] = static_cast<std::uint32_t>(blob.size());
            blob.append(strings[i]);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto head = prefix[i];
        const auto root = suffix[head];
        offsets[i] = offsets[root] + static_cast<std::uint32_t>(lengths[root] - lengths[head]);
    }
    out.add(strings_offsets, bytes_of(offsets));
    out.add(strings_blob, blob);
    out.add(strings_lengths, core::PackedScalarColumn::encode(lengths, sizeof(std::uint32_t)));
}

} // namespace

void add_view(PackWriter& out, const indexer::ReadModel& model) {
    const SymbolTable& t = model.table;
    add_strings(out, t.strings(), model.strings);
    {
        ByteWriter w;
        w.u32(static_cast<std::uint32_t>(t.languages().size()));
        for (const auto& l : t.languages()) {
            w.str(l);
        }
        const std::string bytes = w.take();
        out.add(languages, bytes);
    }
    const auto rows = t.file_rows();
    out.add(file_rows, bytes_of(rows));
    add_column(out, name_sid, t.name_sid);
    add_column(out, qname_sid, t.qname_sid);
    add_column(out, kind, t.kind);
    add_column(out, lang, t.lang);
    add_column(out, file, t.file);
    add_column(out, start_byte, t.start_byte);
    add_column(out, end_byte, t.end_byte);
    add_column(out, start_line, t.start_line);
    add_column(out, end_line, t.end_line);
    add_column(out, parent, t.parent);
    add_column(out, node_id, t.node_id);
    add_column(out, body_xxh3, t.body_xxh3);
    add_column(out, sig_xxh3, t.sig_xxh3);
    add_column(out, doc_sid, t.doc_sid);
    add_column(out, pr_score, t.pr_score);
    add_column(out, flags, t.flags);
    add_column(out, row_file, model.row_file);
    add_column(out, row_def, model.row_def);
    add_column(out, row_node, model.row_node);
    out.add(file_node, encode_scalar_column(std::span<const std::uint32_t>(model.file_node)));
    const auto flat = model.graph.flatten(); // whole: a topology change re-lays them out
    add_column(out, graph_ids, model.graph.ids());
    add_column(out, graph_ref_files, model.graph.ref_files());
    add_column(out, graph_ref_rows, model.graph.ref_rows());
    out.add(graph_out, encode_scalar_column(std::span<const std::uint32_t>(flat.out)));
    out.add(graph_in, encode_scalar_column(std::span<const std::uint32_t>(flat.in)));
    out.add(graph_out_edges, indexer::QueryEdges::pack(flat.out_edges));
    out.add(graph_in_edges, indexer::QueryEdges::pack(flat.in_edges));
}

std::size_t adopt_symbols(const std::shared_ptr<const CheckpointFile>& mapping, SymbolTable& t) {
    const CheckpointFile& f = *mapping;
    const std::shared_ptr<const void> keep = mapping;
    try {
        const auto offsets = array_of<std::uint32_t>(f, strings_offsets, "VIEW strings");
        const auto lengths = core::PackedScalarColumn::adopt(
            f.require(strings_lengths, "VIEW string lengths"), sizeof(std::uint32_t));
        auto store =
            core::StringStore::adopt(f.require(strings_blob, "VIEW blob"), offsets, lengths, keep);
        std::vector<std::string> langs;
        {
            ByteReader r(f.require(languages, "VIEW languages"), "VIEW languages");
            langs.resize(r.count(1));
            for (auto& l : langs) {
                l = std::string(r.str());
            }
            r.expect_done();
        }
        t.name_sid = scalar_column<analysis::Sid>(f, name_sid, "VIEW name", keep);
        t.qname_sid = scalar_column<analysis::Sid>(f, qname_sid, "VIEW qname", keep);
        t.kind = scalar_column<analysis::graph::NodeKind>(f, kind, "VIEW kind", keep);
        t.lang = scalar_column<std::uint8_t>(f, lang, "VIEW lang", keep);
        t.file = scalar_column<analysis::Sid>(f, file, "VIEW file", keep);
        t.start_byte = scalar_column<std::uint32_t>(f, start_byte, "VIEW start_byte", keep);
        t.end_byte = scalar_column<std::uint32_t>(f, end_byte, "VIEW end_byte", keep);
        t.start_line = scalar_column<std::uint32_t>(f, start_line, "VIEW start_line", keep);
        t.end_line = scalar_column<std::uint32_t>(f, end_line, "VIEW end_line", keep);
        t.parent = scalar_column<analysis::index::Row>(f, parent, "VIEW parent", keep);
        t.node_id = scalar_column<std::uint64_t>(f, node_id, "VIEW node_id", keep);
        t.body_xxh3 = scalar_column<std::uint64_t>(f, body_xxh3, "VIEW body", keep);
        t.sig_xxh3 = scalar_column<std::uint64_t>(f, sig_xxh3, "VIEW sig", keep);
        t.doc_sid = scalar_column<analysis::Sid>(f, doc_sid, "VIEW doc", keep);
        t.pr_score = scalar_column<float>(f, pr_score, "VIEW pagerank", keep);
        t.flags = scalar_column<std::uint8_t>(f, flags, "VIEW flags", keep);
        const auto files = array_of<SymbolTable::FileRows>(f, file_rows, "VIEW file rows");
        const auto n_strings = store->size();
        t.restore(std::move(store), std::move(langs), files);
        return n_strings;
    } catch (const core::InvariantError& e) {
        throw CacheRejected("cache::adopt_symbols", "symbol table: " + e.problem());
    }
}

void verify_symbols(const CheckpointFile& checkpoint) {
    checkpoint.verify_sections({strings_offsets,
                                strings_blob,
                                strings_lengths,
                                languages,
                                file_rows,
                                name_sid,
                                qname_sid,
                                kind,
                                lang,
                                file,
                                start_byte,
                                end_byte,
                                start_line,
                                end_line,
                                parent,
                                node_id,
                                body_xxh3,
                                sig_xxh3,
                                doc_sid,
                                pr_score,
                                flags});
}

std::shared_ptr<const indexer::ReadModel>
adopt_view(const std::shared_ptr<const CheckpointFile>& mapping,
           std::vector<indexer::RecordPtr> records, std::string_view search) {
    const CheckpointFile& f = *mapping;
    const std::shared_ptr<const void> keep = mapping;
    auto model = std::make_shared<indexer::ReadModel>();
    try {
        model->strings = adopt_symbols(mapping, model->table);
        model->row_file = scalar_column<std::uint32_t>(f, row_file, "VIEW row_file", keep);
        model->row_def = scalar_column<std::uint32_t>(f, row_def, "VIEW row_def", keep);
        model->row_node = scalar_column<std::uint32_t>(f, row_node, "VIEW row_node", keep);
        const auto fn = core::PackedScalarColumn::adopt(f.require(file_node, "VIEW file_node"),
                                                        sizeof(std::uint32_t));
        model->file_node.reserve(fn.size());
        for (std::size_t i = 0; i < fn.size(); ++i) {
            model->file_node.push_back(static_cast<std::uint32_t>(fn[i]));
        }
        model->graph = QueryGraph::adopt(
            {.ids = scalar_column<std::uint64_t>(f, graph_ids, "VIEW graph ids", keep),
             .ref_files =
                 scalar_column<std::uint32_t>(f, graph_ref_files, "VIEW graph ref files", keep),
             .ref_rows =
                 scalar_column<std::uint32_t>(f, graph_ref_rows, "VIEW graph ref rows", keep),
             .out = core::PackedScalarColumn::adopt(f.require(graph_out, "VIEW graph out offsets"),
                                                    sizeof(std::uint32_t)),
             .in = core::PackedScalarColumn::adopt(f.require(graph_in, "VIEW graph in offsets"),
                                                   sizeof(std::uint32_t)),
             .out_edges = indexer::QueryEdges::adopt(f.require(graph_out_edges, "VIEW out edges")),
             .in_edges = indexer::QueryEdges::adopt(f.require(graph_in_edges, "VIEW in edges"))},
            keep);
        model->records = std::move(records);
        model->saved_search = search;
        model->saved_keep = search.empty() ? nullptr : keep;
        model->check();
    } catch (const core::InvariantError& e) {
        throw CacheRejected("cache::adopt_view", "read model: " + e.problem());
    }
    return model;
}

} // namespace ulsp::cache
