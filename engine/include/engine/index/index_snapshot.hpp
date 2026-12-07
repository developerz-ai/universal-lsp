// One published version of a workspace's index: what every answer reads.
// Immutable: the committer builds a new one and publishes it
// (core::Published); a request acquires once and keeps it, so it never sees
// two versions. The symbol search index is built on first use — a commit
// that nobody searches pays nothing for it.
#ifndef ULSP_ENGINE_INDEX_INDEX_SNAPSHOT_HPP
#define ULSP_ENGINE_INDEX_INDEX_SNAPSHOT_HPP

#include "analysis/index/symbol_table.hpp"
#include "analysis/search/symbol_search.hpp"
#include "engine/index/file_record.hpp"
#include "engine/index/query_graph.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Carried by every answer: how far the snapshot is from the disk.
struct IndexStatus {
    std::uint64_t epoch = 0;
    /// Files known changed on disk and not integrated yet.
    std::vector<std::string> pending;
    /// The disk was walked and compared with this snapshot. False right after
    /// a warm start, until the stat reconcile finished.
    bool reconciled = false;
    /// Live files in the workspace table, indexed or not.
    std::size_t workspace_files = 0;
};

class IndexSnapshot {
public:
    struct Input {
        /// Sorted by path, unique.
        std::vector<RecordPtr> records;
        /// The graph the records' node ids live in. Read during build only.
        const graph_lite_graph* graph = nullptr;
        /// PageRank by node id (0 when unknown).
        std::function<float(std::uint64_t)> pagerank;
        IndexStatus status;
    };

    /// Throws InvariantError when the graph and the records disagree.
    static std::shared_ptr<const IndexSnapshot> build(Input input);

    /// The same index under a new status: shares everything else, so a
    /// commit that changed no file republishes in O(1).
    static std::shared_ptr<const IndexSnapshot> restatus(const IndexSnapshot& from,
                                                         IndexStatus status);

    IndexSnapshot() = default;
    ~IndexSnapshot() = default;
    IndexSnapshot(const IndexSnapshot&) = delete;
    IndexSnapshot& operator=(const IndexSnapshot&) = delete;
    IndexSnapshot(IndexSnapshot&&) = delete;
    IndexSnapshot& operator=(IndexSnapshot&&) = delete;

    const IndexStatus& status() const noexcept { return status_; }

    std::span<const RecordPtr> files() const noexcept { return body_->records; }

    std::optional<std::uint32_t> file_index(std::string_view path) const;

    const analysis::index::SymbolTable& symbols() const noexcept { return body_->table; }

    /// The file (index into files()) and definition index of a symbol row.
    std::uint32_t row_file(analysis::index::Row row) const { return body_->row_file.at(row); }

    std::uint32_t row_def(analysis::index::Row row) const { return body_->row_def.at(row); }

    /// Symbol rows of one file, in definition order.
    std::span<const analysis::index::Row> rows_of_file(std::uint32_t file) const;

    const QueryGraph& graph() const noexcept { return body_->graph; }

    /// Dense graph node of a row / a file; kNoIndex when it has none.
    std::uint32_t row_node(analysis::index::Row row) const { return body_->row_node.at(row); }

    std::uint32_t file_node(std::uint32_t file) const { return body_->file_node.at(file); }

    /// The full search index (trigrams, BM25, prefix), built on first use.
    const analysis::search::SymbolSearch& search() const;

    /// Rows whose normalized name equals normalize(name). Backed by a name
    /// index alone, so lookups never pay for building `search()`.
    std::vector<analysis::index::Row> exact(std::string_view name) const;

    std::size_t symbol_count() const noexcept { return body_->table.size(); }

private:
    /// Everything but the status: immutable, shared by restatus'd snapshots.
    struct Body {
        std::vector<RecordPtr> records;
        analysis::index::SymbolTable table;
        std::vector<std::uint32_t> row_file;
        std::vector<std::uint32_t> row_def;
        std::vector<std::uint32_t> row_node;
        std::vector<std::uint32_t> file_node;
        QueryGraph graph;
        mutable std::once_flag search_once;
        mutable std::unique_ptr<analysis::search::SymbolSearch> search;
        mutable std::once_flag names_once;
        mutable std::unique_ptr<analysis::search::PrefixIndex> names;
    };

    IndexStatus status_;
    std::shared_ptr<const Body> body_;
};

using SnapshotPtr = std::shared_ptr<const IndexSnapshot>;

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_INDEX_SNAPSHOT_HPP
