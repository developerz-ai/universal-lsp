// One published version of a workspace's index: what every answer reads.
// Immutable: the committer derives a new ReadModel (sharing everything a
// change did not touch) and publishes it (core::Published); a request
// acquires once and keeps it, so it never sees two versions.
//
// Row and dense node spaces contain tombstones between compactions: a
// definition that changed has a new row, the old one is `!symbols().live(r)`
// and a removed graph node is `!graph().live(n)`. Lookups and walks return
// live entries only; code that iterates every row or node checks liveness.
//
// The name index behind `exact()` is shared across versions: a new version reuses the
// previous one's and scans only the rows appended since. So does the full
// search index, made on first use — a commit nobody searches pays nothing.
#ifndef ULSP_ENGINE_INDEX_INDEX_SNAPSHOT_HPP
#define ULSP_ENGINE_INDEX_INDEX_SNAPSHOT_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/search/symbol_search.hpp"
#include "engine/core/once.hpp"
#include "engine/index/handles.hpp"
#include "engine/index/read_model.hpp"
#include "engine/workspace/left_out.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::workspace {
class Config;
}

namespace ulsp::indexer {

class BaseNames;
class IndexedRust;
class IndexLayout;
class ReadPlaces;

struct OverLimitFile {
    std::string path;
    std::string language_override;
};

/// Carried by every answer: how far the snapshot is from the disk.
struct UnreadFile;

struct IndexStatus {
    std::uint64_t epoch = 0;
    /// How many files are known changed on disk and not integrated yet. Their names:
    /// WorkspaceIndex::pending(). A copy in every snapshot would cost each chunk of a
    /// cold index the whole backlog.
    std::size_t pending = 0;
    /// The disk was walked and compared with this snapshot. False right after
    /// a warm start, until the stat reconcile finished.
    bool reconciled = false;
    /// Live files in the workspace table, indexed or not.
    std::size_t workspace_files = 0;
    /// The source this index leaves out by ulsp's own judgement: a "nothing calls it" is
    /// not about those files. Null before the disk was walked.
    std::shared_ptr<const workspace::LeftOutReport> left_out = nullptr;
    /// The source over the size limit, by path: no file of this index
    /// (engine/index/unread_files.hpp). Null where there is none.
    std::shared_ptr<const std::vector<UnreadFile>> too_large = nullptr;
    /// What is there and could not be looked at when the disk was last walked: directories (with
    /// their '/'), of which nobody knows what is in them now, those whose `.gitignore` could not be
    /// read among them, files of source, and those without an extension, which may be a script.
    /// What the index has of one is from before. Null where there is none.
    std::shared_ptr<const std::vector<UnreadFile>> unreadable = nullptr;
    /// By file: the signature (workspace::FileTable) of the bytes it was indexed from, 0
    /// where no stat can show that it still has them, as of a pending one. Null before the disk
    /// was walked, and while more files are pending than WorkspaceIndex::bulk_batch: a cold index
    /// publishes at every chunk, and would go through all of its files each time.
    std::shared_ptr<const std::vector<std::uint64_t>> signatures = nullptr;
    /// The settings it was published under: which files rank below the rest. No row holds that,
    /// so an edited `ulsp.toml` needs no parse. Null before the disk was walked.
    std::shared_ptr<const workspace::Config> config = nullptr;
    /// Sorted workspace-relative paths, computed during reconciliation and never persisted.
    std::shared_ptr<const std::vector<OverLimitFile>> over_limit = nullptr;

    /// It has every file that can be read as it is on disk. Only then may an answer say that
    /// something is not there, or that a list has everything (render::qualify; the LSP's
    /// lsp/method_reads.hpp). No wait ends `unreadable`, so it is said beside each answer
    /// (render::freshness), and stops what writes (NameUses::unreadable).
    bool whole() const noexcept { return reconciled && pending == 0; }
};

class IndexSnapshot {
public:
    /// A version over `model`. `previous` (may be null): the version it
    /// follows, whose name index it extends instead of rebuilding.
    /// `languages`: what its files were extracted with, kept alive with it.
    static std::shared_ptr<const IndexSnapshot>
    make(std::shared_ptr<const ReadModel> model, IndexStatus status, const IndexSnapshot* previous,
         std::shared_ptr<const analysis::parse::LanguageRegistry> languages);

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

    const ReadModel& model() const noexcept { return *body_->model; }

    /// The workspace's languages its files were extracted with (the official
    /// ones and what its ulsp.lock installs): what an answer reads a language by.
    const analysis::parse::LanguageRegistry& languages() const noexcept {
        return *body_->languages;
    }

    const std::shared_ptr<const analysis::parse::LanguageRegistry>&
    shared_languages() const noexcept {
        return body_->languages;
    }

    const std::shared_ptr<const ReadModel>& shared_model() const noexcept { return body_->model; }

    /// What the syntax said of places in its files (read_places.hpp), for every version of it.
    ReadPlaces& read_places() const noexcept { return *body_->read_places; }

    std::span<const RecordPtr> files() const noexcept { return model().records(); }

    /// What the paths and languages of files() say (index/index_layout.hpp).
    IndexLayout& layout() const noexcept { return *body_->layout; }

    /// What its types are built on by another name of that (index/base_names.hpp).
    BaseNames& base_names() const noexcept { return *body_->base_names; }

    /// What the paths in its Rust files lead to (index/indexed_rust.hpp).
    IndexedRust& rust() const noexcept { return *body_->rust; }

    std::optional<std::uint32_t> file_index(std::string_view path) const {
        return model().file_index(path);
    }

    const analysis::index::SymbolTable& symbols() const noexcept { return model().table; }

    /// The file (index into files()) and definition index of a live symbol row.
    std::uint32_t row_file(analysis::index::Row row) const { return model().row_file(row); }

    std::uint32_t row_def(analysis::index::Row row) const { return model().row_def(row); }

    /// Symbol rows of one file, in definition order.
    analysis::index::RowRange rows_of_file(std::uint32_t file) const;

    const QueryGraph& graph() const noexcept { return model().graph; }

    /// Dense graph node of a row / a file; kNoIndex when it has none.
    std::uint32_t row_node(analysis::index::Row row) const { return model().row_node.at(row); }

    std::uint32_t file_node(std::uint32_t file) const { return model().file_node.at(file); }

    /// The full search index (trigrams, BM25, prefix), built on first use.
    const analysis::search::SymbolSearch& search() const;

    /// Whether search() has been called: it is in memory for good.
    bool search_loaded() const noexcept {
        return body_->search_ready.load(std::memory_order_acquire);
    }

    /// Live rows whose normalized name equals normalize(name). Backed by a
    /// name index alone, so a lookup never pays for building `search()`, nor
    /// for loading all of the one a cache saved.
    std::vector<analysis::index::Row> exact(std::string_view name) const;

    /// Calls `found(row, edits)` for each live row whose normalized name is normalize(name)
    /// but for at most `edits` slips (PrefixIndex::near_names), over the same name index.
    void
    near_names(std::string_view name, std::size_t edits,
               const std::function<void(analysis::index::Row row, std::size_t edits)>& found) const;

    /// Live Java and Kotlin type rows with this exact package and nested name.
    std::vector<analysis::index::Row> exact_jvm_type(std::string_view qualified) const;

    /// The handles of this version's symbols, made on first use: one pass over a column.
    const Handles& handles() const;

    /// Live symbols.
    std::size_t symbol_count() const noexcept { return model().table.live_count(); }

private:
    /// Names of rows [0, upto), sorted for exact lookup.
    struct NameIndex {
        analysis::search::PrefixIndex index;
        analysis::index::Row upto = 0;
    };

    /// Everything but the status: immutable, shared by restatus'd snapshots.
    struct Body {
        std::shared_ptr<const ReadModel> model;
        std::shared_ptr<const analysis::parse::LanguageRegistry> languages;
        std::shared_ptr<ReadPlaces> read_places; // goes before `languages`, which it borrows
        std::shared_ptr<IndexLayout> layout;     // of every version until a file comes or goes
        std::shared_ptr<IndexedRust> rust;       // of this version alone
        std::shared_ptr<BaseNames> base_names;   // so too
        /// What the last search made in this lineage shares; null: none was.
        analysis::search::SymbolSearch::Shared earlier_search;
        mutable core::Once search_once;
        mutable std::unique_ptr<analysis::search::SymbolSearch> search;
        mutable std::atomic<bool> search_ready{false}; // `search` is set for good
        mutable std::mutex names_mutex;
        mutable std::shared_ptr<const NameIndex> names;
        mutable std::mutex jvm_types_mutex;
        mutable std::shared_ptr<const NameIndex> jvm_types;
        mutable core::Once handles_once;
        mutable Handles handles;
    };

    std::shared_ptr<const NameIndex> names() const;

    IndexStatus status_;
    std::shared_ptr<const Body> body_;
};

using SnapshotPtr = std::shared_ptr<const IndexSnapshot>;

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_INDEX_SNAPSHOT_HPP
