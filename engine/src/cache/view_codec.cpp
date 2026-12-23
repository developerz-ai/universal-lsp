#include "engine/cache/view_codec.hpp"

#include "engine/cache/byte_codec.hpp"

#include <cstring>
#include <string>
#include <utility>

namespace ulsp::cache {
namespace {

using analysis::index::SymbolTable;
using indexer::CandidateSets;
using indexer::EdgeRecords;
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
    // 47 and 48 were the body and signature hash columns until ulix format 19:
    // a FACTS entry's digests hold them, and the symbol diff reads those.
    doc_sid = 49,
    pr_score,
    flags,
    row_file,
    row_def,
    row_node,
    file_node,
    graph_ids,
    graph_refs,
    graph_out,
    graph_in,
    graph_out_edges,
    graph_in_edges,
    graph_set_rows,
    graph_set_targets,
    graph_set_sources,
    key_prefix,
};

template <class T>
std::string_view bytes_of(std::span<const T> v) {
    return {reinterpret_cast<const char*>(v.data()), v.size_bytes()};
}

template <class T>
std::string_view bytes_of(const std::vector<T>& v) {
    return bytes_of(std::span<const T>(v));
}

/// A column as one chunk per copy-on-write segment: an edit that appends rows
/// or flips a few values rewrites only the segments it touched.
template <class T>
void add_column(PackWriter& out, std::uint32_t id, const core::CowArray<T>& array) {
    std::vector<std::string_view> chunks;
    array.for_each_span([&](std::span<const T> s) { chunks.push_back(bytes_of(s)); });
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
core::CowArray<T> column(const CheckpointFile& f, std::uint32_t id, const char* name,
                         const std::shared_ptr<const void>& keep) {
    std::vector<std::span<const T>> segments;
    for (const auto chunk : f.chunks(id, name)) {
        segments.push_back(array_in<T>(chunk, name));
    }
    try {
        return core::CowArray<T>::adopt_segments(segments, keep);
    } catch (const core::InvariantError& e) {
        throw CacheRejected("cache::adopt_view",
                            std::string("column ") + name + ": " + e.problem());
    }
}

} // namespace

void add_view(PackWriter& out, const indexer::ReadModel& model) {
    const SymbolTable& t = model.table;
    const auto& store = t.strings();
    std::vector<std::uint32_t> offsets{0};
    std::string blob;
    for (std::size_t i = 0; i < model.strings; ++i) {
        blob += store.str(static_cast<core::StringStore::Id>(i));
        offsets.push_back(static_cast<std::uint32_t>(blob.size()));
    }
    out.add(strings_offsets, bytes_of(offsets));
    out.add(strings_blob, blob);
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
    add_column(out, doc_sid, t.doc_sid);
    add_column(out, pr_score, t.pr_score);
    add_column(out, flags, t.flags);
    add_column(out, key_prefix, t.key_prefix);
    add_column(out, row_file, model.row_file);
    add_column(out, row_def, model.row_def);
    add_column(out, row_node, model.row_node);
    out.add(file_node, bytes_of(model.file_node));
    std::vector<std::uint32_t> names(model.graph.size()); // a file is nobody's candidate
    for (std::uint32_t v = 0; v < names.size(); ++v) {
        if (const auto row = model.graph.ref(v).row; row != indexer::kNoIndex) {
            names[v] = t.name_sid[row];
        }
    }
    const auto edges = model.graph.packed(names); // whole: a topology change re-lays them out
    add_column(out, graph_ids, model.graph.ids());
    add_column(out, graph_refs, model.graph.refs());
    out.add(graph_out, bytes_of(edges.offsets[indexer::out_side]));
    out.add(graph_in, bytes_of(edges.offsets[indexer::in_side]));
    out.add(graph_out_edges, edges.records[indexer::out_side]);
    out.add(graph_in_edges, edges.records[indexer::in_side]);
    out.add(graph_set_rows, bytes_of(edges.sets.rows));
    out.add(graph_set_targets, edges.sets.members[indexer::out_side]);
    out.add(graph_set_sources, edges.sets.members[indexer::in_side]);
}

std::size_t adopt_symbols(const std::shared_ptr<const CheckpointFile>& mapping, SymbolTable& t) {
    const CheckpointFile& f = *mapping;
    const std::shared_ptr<const void> keep = mapping;
    try {
        const auto offsets = array_of<std::uint32_t>(f, strings_offsets, "VIEW strings");
        auto store = core::StringStore::adopt(f.require(strings_blob, "VIEW blob"), offsets, keep);
        std::vector<std::string> langs;
        {
            ByteReader r(f.require(languages, "VIEW languages"), "VIEW languages");
            langs.resize(r.count(1));
            for (auto& l : langs) {
                l = std::string(r.str());
            }
            r.expect_done();
        }
        t.name_sid = column<analysis::Sid>(f, name_sid, "VIEW name", keep);
        t.qname_sid = column<analysis::Sid>(f, qname_sid, "VIEW qname", keep);
        t.kind = column<analysis::graph::NodeKind>(f, kind, "VIEW kind", keep);
        t.lang = column<std::uint8_t>(f, lang, "VIEW lang", keep);
        t.file = column<analysis::Sid>(f, file, "VIEW file", keep);
        t.start_byte = column<std::uint32_t>(f, start_byte, "VIEW start_byte", keep);
        t.end_byte = column<std::uint32_t>(f, end_byte, "VIEW end_byte", keep);
        t.start_line = column<std::uint32_t>(f, start_line, "VIEW start_line", keep);
        t.end_line = column<std::uint32_t>(f, end_line, "VIEW end_line", keep);
        t.parent = column<analysis::index::Row>(f, parent, "VIEW parent", keep);
        t.node_id = column<std::uint64_t>(f, node_id, "VIEW node_id", keep);
        t.doc_sid = column<analysis::Sid>(f, doc_sid, "VIEW doc", keep);
        t.pr_score = column<float>(f, pr_score, "VIEW pagerank", keep);
        t.flags = column<std::uint8_t>(f, flags, "VIEW flags", keep);
        t.key_prefix = column<std::uint32_t>(f, key_prefix, "VIEW key prefix", keep);
        const auto files = array_of<SymbolTable::FileRows>(f, file_rows, "VIEW file rows");
        const auto n_strings = offsets.size() - 1;
        for (std::size_t r = 0; r < t.size(); ++r) {
            const auto max_sid = std::max({t.name_sid[r], t.qname_sid[r], t.file[r], t.doc_sid[r]});
            if (max_sid >= n_strings || t.lang[r] >= langs.size()) {
                throw CacheRejected("cache::adopt_symbols", "row " + std::to_string(r) +
                                                                " names a string or language "
                                                                "the view does not hold");
            }
        }
        t.restore(std::move(store), std::move(langs), files);
        return n_strings;
    } catch (const core::InvariantError& e) {
        throw CacheRejected("cache::adopt_symbols", "symbol table: " + e.problem());
    }
}

void verify_symbols(const CheckpointFile& checkpoint) {
    checkpoint.verify_sections({strings_offsets, strings_blob, languages, file_rows, name_sid,
                                qname_sid, kind, lang, file, start_byte, end_byte, start_line,
                                end_line, parent, node_id, doc_sid, pr_score, flags, key_prefix});
}

std::shared_ptr<const indexer::ReadModel>
adopt_view(const std::shared_ptr<const CheckpointFile>& mapping,
           std::vector<indexer::RecordPtr> records, std::string_view search) {
    const CheckpointFile& f = *mapping;
    const std::shared_ptr<const void> keep = mapping;
    auto model = std::make_shared<indexer::ReadModel>();
    try {
        model->strings = adopt_symbols(mapping, model->table);
        model->row_file = column<std::uint32_t>(f, row_file, "VIEW row_file", keep);
        model->row_def = column<std::uint32_t>(f, row_def, "VIEW row_def", keep);
        model->row_node = column<std::uint32_t>(f, row_node, "VIEW row_node", keep);
        const auto fn = array_of<std::uint32_t>(f, file_node, "VIEW file_node");
        model->file_node.assign(fn.begin(), fn.end());
        model->graph = QueryGraph::adopt(
            {.ids = column<std::uint64_t>(f, graph_ids, "VIEW graph ids", keep),
             .refs = column<indexer::NodeRef>(f, graph_refs, "VIEW graph refs", keep),
             .out = array_of<std::uint32_t>(f, graph_out, "VIEW graph out offsets"),
             .in = array_of<std::uint32_t>(f, graph_in, "VIEW graph in offsets"),
             .records = {EdgeRecords::adopt(f.require(graph_out_edges, "VIEW out edges")),
                         EdgeRecords::adopt(f.require(graph_in_edges, "VIEW in edges"))},
             .sets = {.rows = array_of<CandidateSets::Row>(f, graph_set_rows, "VIEW sets"),
                      .members =
                          {EdgeRecords::adopt(f.require(graph_set_targets, "VIEW set targets")),
                           EdgeRecords::adopt(f.require(graph_set_sources, "VIEW set sources"))}}},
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
