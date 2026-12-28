#include "index/saved_index.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::kNone;
using analysis::index::Row;
using analysis::resolve::kNoFile;

analysis::extract::DefKind kind_of(const analysis::index::SymbolTable& table, Row row) {
    if (const auto kind = analysis::graph::def_kind(table.kind[row])) {
        return *kind;
    }
    throw core::InvariantError("indexer::SavedIndex",
                               "row " + std::to_string(row) + " has no definition's kind",
                               "rebuild the index (ulsp index --rebuild)");
}

} // namespace

SavedIndex::Rows SavedIndex::rows_by(const analysis::index::SymbolTable& table,
                                     const core::CowArray<analysis::Sid>& name,
                                     std::size_t strings) {
    Rows out;
    out.first.assign(strings + 1, 0);
    const auto rows = static_cast<Row>(table.size());
    for (Row r = 0; r < rows; ++r) {
        out.first[name[r] + 1] += table.live(r) ? 1U : 0U;
    }
    for (std::size_t s = 0; s < strings; ++s) {
        out.first[s + 1] += out.first[s];
    }
    out.rows.resize(out.first.back());
    auto next = out.first;
    for (Row r = 0; r < rows; ++r) {
        if (table.live(r)) {
            out.rows[next[name[r]]++] = r;
        }
    }
    return out;
}

SavedIndex::SavedIndex(std::shared_ptr<const ReadModel> model,
                       std::shared_ptr<const cache::StoredResolutions> resolutions,
                       GraphId node_end)
    : model_(std::move(model)), resolutions_(std::move(resolutions)), node_end_(node_end) {
    const auto& records = model_->records();
    files_.assign(records.size(), kNoFile);
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        if (!records[i]->is_config()) {
            files_[i] = static_cast<FileId>(records_.size());
            records_.push_back(i);
        }
    }
    if (resolutions_->files() != records_.size()) {
        throw core::InvariantError("indexer::SavedIndex",
                                   std::to_string(resolutions_->files()) +
                                       " cached resolutions for " +
                                       std::to_string(records_.size()) + " source files",
                                   "save one resolution per source record");
    }
    const auto& ids = model_->graph.ids();
    for (std::uint32_t n = 0; n < ids.size(); ++n) {
        if (ids[n] >= node_end_) {
            throw core::InvariantError("indexer::SavedIndex",
                                       "node " + std::to_string(ids[n]) +
                                           " is past the last one, " +
                                           std::to_string(node_end_ - 1),
                                       "save the node end with the graph it is of");
        }
    }
    by_name_ = rows_by(model_->table, model_->table.name_sid, model_->strings);
    by_qname_ = rows_by(model_->table, model_->table.qname_sid, model_->strings);
}

bool SavedIndex::may_have(FileId file, std::string_view name) const {
    return analysis::extract::may_have(record(file).extracted->beside().words, name);
}

void SavedIndex::add_rows(const Rows& by, std::string_view name, std::vector<Def>& out) const {
    const auto& table = model_->table;
    const auto sid = table.strings().find(name);
    if (!sid || *sid + std::size_t{1} >= by.first.size()) { // interned since it was saved
        return;
    }
    const auto begin = static_cast<std::ptrdiff_t>(out.size());
    for (auto at = by.first[*sid]; at < by.first[*sid + 1]; ++at) {
        const Row row = by.rows[at];
        if ((table.flags[row] & analysis::index::symbol_flags::confined) != 0) {
            continue;
        }
        bool global = true;
        for (Row p = table.parent[row]; p != analysis::index::SymbolTable::kNoRow;
             p = table.parent[p]) {
            global = global && !analysis::graph::callable(table.kind[p]);
        }
        const auto kind = kind_of(table, row);
        const auto around = table.parent[row];
        out.push_back(
            {.ref = {files_[model_->row_file(row)], model_->row_def(row)},
             .kind = kind,
             .global = global,
             .extension = (table.flags[row] & analysis::index::symbol_flags::extension) != 0,
             .of_interface = kind == analysis::extract::DefKind::method &&
                             around != analysis::index::SymbolTable::kNoRow &&
                             table.kind[around] == analysis::graph::NodeKind::interface});
    }
    std::ranges::sort(out.begin() + begin, out.end(), {},
                      [](const Def& d) { return std::pair{d.ref.file, d.ref.def}; });
}

void SavedIndex::add_named(std::string_view name, std::vector<Def>& out) const {
    add_rows(by_name_, name, out);
}

void SavedIndex::add_qualified(std::string_view name, std::vector<Def>& out) const {
    add_rows(by_qname_, name, out);
}

void SavedIndex::add_consulting(std::string_view name, std::vector<FileId>& out) const {
    const auto files = resolutions_->consulting(name);
    out.insert(out.end(), files.begin(), files.end());
}

void SavedIndex::add_waiting(std::string_view stem, std::vector<FileId>& out) const {
    const auto files = resolutions_->waiting(stem);
    out.insert(out.end(), files.begin(), files.end());
}

void SavedIndex::add_importers(FileId file, std::vector<FileId>& out) const {
    const auto& graph = model_->graph;
    for (const QueryEdge& e : graph.in(dense(record(file).file_node))) {
        if (e.kind == analysis::graph::EdgeKind::imports) {
            out.push_back(files_[graph.ref(e.node).file]);
        }
    }
}

bool SavedIndex::knows(std::string_view name) const {
    const auto sid = model_->table.strings().find(name);
    return (sid && *sid < model_->strings) || !resolutions_->consulting(name).empty();
}

std::vector<SavedIndex::GraphId> SavedIndex::nodes(FileId file) const {
    const auto& of = record(file);
    std::vector<GraphId> out{of.file_node};
    out.insert(out.end(), of.def_nodes.begin(), of.def_nodes.end());
    return out;
}

SavedIndex::GraphId SavedIndex::node(SymRef ref) const {
    const auto& of = record(ref.file);
    return ref.def == kNone ? of.file_node : of.def_nodes.at(ref.def);
}

std::uint32_t SavedIndex::dense(GraphId node) const {
    const auto at = model_->graph.dense(node);
    if (!at) {
        throw core::InvariantError("indexer::SavedIndex",
                                   "node " + std::to_string(node) + " is not in the saved graph",
                                   "ask for nodes that nodes() or an edge named");
    }
    return *at;
}

std::optional<SavedIndex::SymRef> SavedIndex::symbol_of(GraphId node) const {
    const auto at = model_->graph.dense(node);
    if (!at) {
        return std::nullopt;
    }
    const auto ref = model_->graph.ref(*at);
    return SymRef{files_[ref.file], ref.row == kNoIndex ? kNone : model_->row_def(ref.row)};
}

analysis::graph::NodeKind SavedIndex::kind(GraphId node) const {
    const auto ref = model_->graph.ref(dense(node));
    return ref.row == kNoIndex ? analysis::graph::NodeKind::file : model_->table.kind[ref.row];
}

void SavedIndex::add_edges(GraphId node, std::vector<analysis::graph::EdgeEnds>& out) const {
    const auto& graph = model_->graph;
    const auto at = dense(node);
    for (const QueryEdge& e : graph.out(at)) {
        out.push_back({node, graph.id(e.node), e.kind, e.provenance, e.candidates});
    }
    for (const QueryEdge& e : graph.in(at)) {
        if (e.node != at) {
            out.push_back({graph.id(e.node), node, e.kind, e.provenance, e.candidates});
        }
    }
}

} // namespace ulsp::indexer
