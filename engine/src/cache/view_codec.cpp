#include "engine/cache/view_codec.hpp"

#include "engine/cache/byte_codec.hpp"

#include <cstring>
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
    graph_refs,
    graph_out,
    graph_in,
    graph_out_edges,
    graph_in_edges,
};

template <class T>
std::string bytes_of(const core::CowArray<T>& array) {
    std::string out;
    out.reserve(array.size() * sizeof(T));
    array.for_each_span([&](std::span<const T> s) {
        out.append(reinterpret_cast<const char*>(s.data()), s.size_bytes());
    });
    return out;
}

template <class T>
std::string bytes_of(const std::vector<T>& v) {
    return {reinterpret_cast<const char*>(v.data()), v.size() * sizeof(T)};
}

/// A section as an array of T, zero-copy (sections are 8-byte aligned).
template <class T>
std::span<const T> array_of(const UlixFile& f, std::uint32_t id, const char* name) {
    const auto bytes = f.require(id, name);
    if (bytes.size() % sizeof(T) != 0 ||
        reinterpret_cast<std::uintptr_t>(bytes.data()) % alignof(T) != 0) {
        throw CacheRejected("cache::adopt_view", std::string("section ") + name + " holds " +
                                                     std::to_string(bytes.size()) +
                                                     " bytes, not whole aligned elements");
    }
    return {reinterpret_cast<const T*>(bytes.data()), bytes.size() / sizeof(T)};
}

template <class T>
core::CowArray<T> column(const UlixFile& f, std::uint32_t id, const char* name,
                         const std::shared_ptr<const void>& keep) {
    return core::CowArray<T>::adopt(array_of<T>(f, id, name), keep);
}

} // namespace

void add_view(UlixWriter& out, const indexer::ReadModel& model) {
    const SymbolTable& t = model.table;
    const auto& store = t.strings();
    std::vector<std::uint32_t> offsets{0};
    std::string blob;
    for (std::size_t i = 0; i < model.strings; ++i) {
        blob += store.str(static_cast<core::StringStore::Id>(i));
        offsets.push_back(static_cast<std::uint32_t>(blob.size()));
    }
    out.add(strings_offsets, bytes_of(offsets));
    out.add(strings_blob, std::move(blob));
    {
        ByteWriter w;
        w.u32(static_cast<std::uint32_t>(t.languages().size()));
        for (const auto& l : t.languages()) {
            w.str(l);
        }
        out.add(languages, w.take());
    }
    out.add(file_rows, bytes_of(t.file_rows()));
    out.add(name_sid, bytes_of(t.name_sid));
    out.add(qname_sid, bytes_of(t.qname_sid));
    out.add(kind, bytes_of(t.kind));
    out.add(lang, bytes_of(t.lang));
    out.add(file, bytes_of(t.file));
    out.add(start_byte, bytes_of(t.start_byte));
    out.add(end_byte, bytes_of(t.end_byte));
    out.add(start_line, bytes_of(t.start_line));
    out.add(end_line, bytes_of(t.end_line));
    out.add(parent, bytes_of(t.parent));
    out.add(node_id, bytes_of(t.node_id));
    out.add(body_xxh3, bytes_of(t.body_xxh3));
    out.add(sig_xxh3, bytes_of(t.sig_xxh3));
    out.add(doc_sid, bytes_of(t.doc_sid));
    out.add(pr_score, bytes_of(t.pr_score));
    out.add(flags, bytes_of(t.flags));
    out.add(row_file, bytes_of(model.row_file));
    out.add(row_def, bytes_of(model.row_def));
    out.add(row_node, bytes_of(model.row_node));
    out.add(file_node, bytes_of(model.file_node));
    const auto flat = model.graph.flatten();
    out.add(graph_ids, bytes_of(model.graph.ids()));
    out.add(graph_refs, bytes_of(model.graph.refs()));
    out.add(graph_out, bytes_of(flat.out));
    out.add(graph_in, bytes_of(flat.in));
    out.add(graph_out_edges, bytes_of(flat.out_edges));
    out.add(graph_in_edges, bytes_of(flat.in_edges));
}

std::shared_ptr<const indexer::ReadModel> adopt_view(const std::shared_ptr<const UlixFile>& mapping,
                                                     std::vector<indexer::RecordPtr> records,
                                                     std::string_view search) {
    const UlixFile& f = *mapping;
    const std::shared_ptr<const void> keep = mapping;
    auto model = std::make_shared<indexer::ReadModel>();
    try {
        const auto offsets = array_of<std::uint32_t>(f, strings_offsets, "VIEW strings");
        auto store = core::StringStore::adopt(f.require(strings_blob, "VIEW blob"), offsets, keep);
        std::vector<std::string> langs;
        {
            ByteReader r(f.require(languages, "VIEW languages"), "VIEW languages");
            langs.resize(r.count(4));
            for (auto& l : langs) {
                l = std::string(r.str());
            }
            r.expect_done();
        }
        auto& t = model->table;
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
        t.body_xxh3 = column<std::uint64_t>(f, body_xxh3, "VIEW body", keep);
        t.sig_xxh3 = column<std::uint64_t>(f, sig_xxh3, "VIEW sig", keep);
        t.doc_sid = column<analysis::Sid>(f, doc_sid, "VIEW doc", keep);
        t.pr_score = column<float>(f, pr_score, "VIEW pagerank", keep);
        t.flags = column<std::uint8_t>(f, flags, "VIEW flags", keep);
        const auto files = array_of<SymbolTable::FileRows>(f, file_rows, "VIEW file rows");
        const auto n_strings = offsets.size() - 1;
        for (std::size_t r = 0; r < t.size(); ++r) {
            const auto max_sid = std::max({t.name_sid[r], t.qname_sid[r], t.file[r], t.doc_sid[r]});
            if (max_sid >= n_strings || t.lang[r] >= langs.size()) {
                throw CacheRejected("cache::adopt_view", "row " + std::to_string(r) +
                                                             " names a string or language "
                                                             "the view does not hold");
            }
        }
        t.restore(std::move(store), std::move(langs), files);
        model->strings = n_strings;
        model->row_file = column<std::uint32_t>(f, row_file, "VIEW row_file", keep);
        model->row_def = column<std::uint32_t>(f, row_def, "VIEW row_def", keep);
        model->row_node = column<std::uint32_t>(f, row_node, "VIEW row_node", keep);
        const auto fn = array_of<std::uint32_t>(f, file_node, "VIEW file_node");
        model->file_node.assign(fn.begin(), fn.end());
        model->graph = QueryGraph::adopt(
            {.ids = array_of<std::uint64_t>(f, graph_ids, "VIEW graph ids"),
             .refs = array_of<indexer::NodeRef>(f, graph_refs, "VIEW graph refs"),
             .out = array_of<QueryGraph::Adj>(f, graph_out, "VIEW graph out"),
             .in = array_of<QueryGraph::Adj>(f, graph_in, "VIEW graph in"),
             .out_edges = array_of<indexer::QueryEdge>(f, graph_out_edges, "VIEW out edges"),
             .in_edges = array_of<indexer::QueryEdge>(f, graph_in_edges, "VIEW in edges")},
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
