#include "engine/index/index_snapshot.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {

std::shared_ptr<const IndexSnapshot> IndexSnapshot::build(Input input) {
    auto snap = std::make_shared<IndexSnapshot>();
    snap->status_ = std::move(input.status);
    auto body = std::make_shared<Body>();
    body->records = std::move(input.records);
    auto& table = body->table;

    std::vector<std::uint64_t> ids;
    std::vector<NodeRef> refs;
    for (std::uint32_t f = 0; f < body->records.size(); ++f) {
        const FileRecord& record = *body->records[f];
        if (f != 0 && !(body->records[f - 1]->path < record.path)) {
            throw core::InvariantError("indexer::IndexSnapshot::build",
                                       "records out of order at '" + record.path + "'",
                                       "pass records sorted by path, each path once");
        }
        if (record.is_config()) {
            continue;
        }
        const Extracted& ex = *record.extracted;
        if (record.def_nodes.size() != ex.facts.defs.size() ||
            ex.digests.size() != ex.facts.defs.size() || record.file_node == 0) {
            throw core::InvariantError("indexer::IndexSnapshot::build",
                                       "'" + record.path + "' has " +
                                           std::to_string(ex.facts.defs.size()) + " defs, " +
                                           std::to_string(record.def_nodes.size()) + " nodes and " +
                                           std::to_string(ex.digests.size()) + " digests",
                                       "materialize the file before publishing it");
        }
        ids.push_back(record.file_node);
        refs.push_back({f, kNoIndex});
        const auto first = static_cast<analysis::index::Row>(table.size());
        table.add_file(record.path, ex.facts, {}, record.def_nodes);
        for (std::uint32_t d = 0; d < ex.facts.defs.size(); ++d) {
            const auto row = first + d;
            const DefDigest& dg = ex.digests[d];
            table.set_text_digest(row, dg.doc_head, dg.body, dg.signature);
            table.pr_score[row] = input.pagerank ? input.pagerank(record.def_nodes[d]) : 0.0F;
            body->row_file.push_back(f);
            body->row_def.push_back(d);
            ids.push_back(record.def_nodes[d]);
            refs.push_back({f, row});
        }
    }

    body->graph = QueryGraph::build(input.graph, std::move(ids), std::move(refs));
    body->row_node.assign(table.size(), kNoIndex);
    body->file_node.assign(body->records.size(), kNoIndex);
    for (std::uint32_t n = 0; n < body->graph.size(); ++n) {
        const NodeRef& ref = body->graph.ref(n);
        if (ref.row == kNoIndex) {
            body->file_node[ref.file] = n;
        } else {
            body->row_node[ref.row] = n;
        }
    }
    snap->body_ = std::move(body);
    return snap;
}

std::shared_ptr<const IndexSnapshot> IndexSnapshot::restatus(const IndexSnapshot& from,
                                                             IndexStatus status) {
    auto snap = std::make_shared<IndexSnapshot>();
    snap->status_ = std::move(status);
    snap->body_ = from.body_;
    return snap;
}

std::optional<std::uint32_t> IndexSnapshot::file_index(std::string_view path) const {
    const auto& records = body_->records;
    const auto it = std::lower_bound(
        records.begin(), records.end(), path,
        [](const RecordPtr& r, std::string_view p) { return std::string_view(r->path) < p; });
    if (it == records.end() || (*it)->path != path) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(it - records.begin());
}

std::span<const analysis::index::Row> IndexSnapshot::rows_of_file(std::uint32_t file) const {
    return body_->table.rows_of(body_->records.at(file)->path);
}

const analysis::search::SymbolSearch& IndexSnapshot::search() const {
    const Body& b = *body_;
    std::call_once(b.search_once,
                   [&b] { b.search = std::make_unique<analysis::search::SymbolSearch>(b.table); });
    return *b.search;
}

std::vector<analysis::index::Row> IndexSnapshot::exact(std::string_view name) const {
    const Body& b = *body_;
    std::call_once(b.names_once, [&b] {
        auto names = std::make_unique<analysis::search::PrefixIndex>();
        for (analysis::index::Row r = 0; r < b.table.size(); ++r) {
            names->add(r, b.table.name(r));
        }
        names->finish();
        b.names = std::move(names);
    });
    return b.names->exact(name);
}

} // namespace ulsp::indexer
