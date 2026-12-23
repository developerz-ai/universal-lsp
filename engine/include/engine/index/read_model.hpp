// The data every answer reads — file records, the symbol table, the query
// graph and the maps between them — updated per commit in O(change), not
// rebuilt. A commit copies the published model (cheap: every column is
// copy-on-write, see core::CowArray), applies a ReadModelChange to the copy
// and publishes it; everything the change did not touch is shared with the
// previous version.
//
// Rows and dense nodes are append-only: a changed file's definitions get new
// rows (its old rows become tombstones), a kept graph node keeps its dense
// index. `garbage()` measures what tombstones and superseded edge slices
// hold; past a threshold the owner calls `compacted()`, an O(N) rebuild that
// drops them.
#ifndef ULSP_ENGINE_INDEX_READ_MODEL_HPP
#define ULSP_ENGINE_INDEX_READ_MODEL_HPP

#include "analysis/index/symbol_table.hpp"
#include "engine/index/file_record.hpp"
#include "engine/index/query_graph.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// One graph edge in graph-lite node ids.
struct GraphEdge {
    std::uint64_t from = 0;
    std::uint64_t to = 0;
    analysis::graph::EdgeKind kind = analysis::graph::EdgeKind::calls;
    analysis::graph::Provenance provenance = analysis::graph::Provenance::resolved;
    std::uint32_t candidates = 0;

    friend bool operator==(const GraphEdge&, const GraphEdge&) = default;
    friend auto operator<=>(const GraphEdge&, const GraphEdge&) = default;
};

/// A file whose record or out-edges changed in a commit.
struct FileUpdate {
    /// With node ids. The same pointer as the model holds: only edges changed.
    RecordPtr record;
    /// Every out-edge of the file's nodes (duplicates are dropped here).
    std::vector<GraphEdge> edges;
};

struct ReadModelChange {
    std::vector<FileUpdate> upserts;
    std::vector<std::string> removals;
    /// PageRank by graph-lite node id.
    std::function<float(std::uint64_t)> pagerank;
    /// PageRank was recomputed: every row's score is refreshed, not just new rows'.
    bool rescored = false;
};

/// The records of a version, sorted by path, unique. The read model and its symbol table,
/// which asks for the docs, hold one list, and a copy of the model shares it.
class RecordList final : public analysis::index::DocHeads {
public:
    explicit RecordList(std::vector<RecordPtr> records) : records_(std::move(records)) {}

    const std::vector<RecordPtr>& all() const noexcept { return records_; }

    /// Its index; nullopt when no record has `path`.
    std::optional<std::uint32_t> find(std::string_view path) const;

    std::vector<std::string> doc_heads(std::string_view path) const override;

private:
    std::vector<RecordPtr> records_;
};

class ReadModel {
public:
    static std::uint64_t next_lineage() noexcept;

    /// Applies `change`. Throws InvariantError when it disagrees with the
    /// model (an edge to a node no record holds, a removed path not held) —
    /// the model is then unusable; build a new one.
    void apply(const ReadModelChange& change);

    /// Refreshes every row's PageRank: `score` by graph-lite node id.
    void rescore(const std::function<float(std::uint64_t)>& score);

    /// The same answers without tombstones and superseded edge slices.
    ReadModel compacted() const;

    /// Share of rows, nodes and edge slots held by tombstones and superseded
    /// slices, in [0, 1).
    double garbage() const noexcept;

    const std::vector<RecordPtr>& records() const noexcept { return records_->all(); }

    std::optional<std::uint32_t> file_index(std::string_view path) const {
        return records_->find(path);
    }

    /// The file (index into records) of row `row`.
    std::uint32_t row_file(analysis::index::Row row) const { return graph.row_file().at(row); }

    /// Which definition of its file live row `row` is.
    std::uint32_t row_def(analysis::index::Row row) const {
        return row - file_row.at(row_file(row));
    }

    /// The graph-lite id of the node live row `row` is.
    std::uint64_t node_id(analysis::index::Row row) const { return graph.id(row_node.at(row)); }

    /// The records of a cache, for the table it set.
    void adopt_records(std::vector<RecordPtr> records);

    /// Throws InvariantError when the parts disagree (sizes, a record whose
    /// node or rows the graph and table do not hold): run on a model read
    /// from a cache before trusting it.
    void check() const;

    /// Every out-edge of a record's nodes, in graph-lite ids (for compaction
    /// and for checking a model against its graph).
    std::vector<GraphEdge> out_edges(const FileRecord& record) const;

    /// Changes when rows are renumbered (a fresh build, a compaction): an
    /// index over rows of another lineage cannot be reused.
    std::uint64_t lineage = next_lineage();
    analysis::index::SymbolTable table;
    /// Per row: its dense node (its file: the graph's row_file()).
    core::CowArray<std::uint32_t> row_node;
    /// Per record: the dense node of the file (kNoIndex for a config).
    std::vector<std::uint32_t> file_node;
    /// Per record: its first row (kNoIndex for one without rows); the others follow in the
    /// order of its definitions.
    std::vector<std::uint32_t> file_row;
    QueryGraph graph;
    /// Strings of the table's store this version uses (ids below it).
    std::size_t strings = 0;
    /// The search index a cache saved for this table (SymbolSearch::save), kept
    /// alive by `saved_keep`: still good after a change, for the rows it covers.
    std::string_view saved_search;
    std::shared_ptr<const void> saved_keep;

private:
    /// The one place records_ changes: the table asks the same list.
    void set_records(std::vector<RecordPtr> records);

    std::shared_ptr<const RecordList> records_ =
        std::make_shared<const RecordList>(std::vector<RecordPtr>{});
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_READ_MODEL_HPP
