// Every definition in the workspace as one row of struct-of-arrays columns.
// The graph holds topology only; names, positions, hashes and scores live
// here, where search scans them column by column.
//
// Rows are append-only: removing a file tombstones its rows (symbol_flags::dead) and
// a search index built afterwards skips them. Build the search index from a
// settled table; the table itself is mutated on the workspace Strand only.
//
// Versions share storage: the columns are copy-on-write segments
// (core::CowArray) and the strings live in one append-only core::StringStore,
// so copying a table is O(rows / 4096) and the copy pays only for the rows it
// changes. Copy only a table nobody writes again (a published version).
#ifndef ULSP_ANALYSIS_INDEX_SYMBOL_TABLE_HPP
#define ULSP_ANALYSIS_INDEX_SYMBOL_TABLE_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/symbol_key.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/cow_array.hpp"
#include "engine/core/string_store.hpp"

#include <cstdint>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::index {

using Row = std::uint32_t;

namespace symbol_flags {
inline constexpr std::uint8_t dead = 1U << 0U;
/// Under a test directory or named like a test file.
inline constexpr std::uint8_t test = 1U << 1U;
/// Vendored or generated: third_party/, vendor/, node_modules/, *.generated.*, *.pb.*.
inline constexpr std::uint8_t vendored = 1U << 2U;
inline constexpr std::uint8_t exported = 1U << 3U;
} // namespace symbol_flags

/// The rows of one file: contiguous, in definition order.
using RowRange = std::ranges::iota_view<Row, Row>;

class SymbolTable {
public:
    SymbolTable();

    /// Appends `facts`' definitions. `text` (may be empty) feeds the doc
    /// head; `nodes` (may be empty) is the graph
    /// node of each definition, in defs order. Replaces an earlier add of
    /// the same path.
    void add_file(std::string_view path, const extract::FileFacts& facts, std::string_view text,
                  std::span<const std::uint64_t> nodes);
    void remove_file(std::string_view path);

    /// Sets the column add_file derives from the file's text (the doc head)
    /// for a row added without it: the engine cache restores a table from
    /// FileFacts and this, never re-reading sources. A definition's body and
    /// signature hashes are not columns: the one reader (the symbol diff)
    /// takes them from the file's digests, where the cache already has them.
    void set_text_digest(Row r, std::string_view doc_head);

    std::size_t size() const noexcept { return name_sid.size(); }

    /// Rows not tombstoned.
    std::size_t live_count() const noexcept { return live_; }

    bool live(Row r) const noexcept { return (flags[r] & symbol_flags::dead) == 0; }

    std::string_view name(Row r) const { return strings_->str(name_sid[r]); }

    std::string_view qualified_name(Row r) const { return strings_->str(qname_sid[r]); }

    std::string_view path(Row r) const { return strings_->str(file[r]); }

    std::string_view doc_head(Row r) const { return strings_->str(doc_sid[r]); }

    std::string_view language(Row r) const { return languages_.at(lang[r]); }

    /// The table's strings (shared with every copy of it).
    const core::StringStore& strings() const noexcept { return *strings_; }

    /// Rows of one file, in definition order; empty for an unknown path.
    RowRange rows_of(std::string_view path) const;

    /// The stable key of a live row (extract::symbol_keys of its file, from
    /// the columns alone: the ordinal counts the file's earlier rows of the
    /// same qualified name and kind).
    extract::SymbolKey key(Row r) const;

    /// What a cache persists beside the columns, and hands back to restore().
    struct FileRows {
        Sid path = 0;
        Row first = 0;
        Row count = 0;
    };

    std::vector<FileRows> file_rows() const;

    const std::vector<std::string>& languages() const noexcept { return languages_; }

    /// A table whose columns were assigned by a cache (zero-copy, see
    /// core::CowArray::adopt) over `strings`; rebuilds the file index and
    /// the live count. Throws InvariantError when the parts disagree.
    void restore(std::shared_ptr<core::StringStore> strings, std::vector<std::string> languages,
                 std::span<const FileRows> files);

    // Columns, one entry per row.
    core::CowArray<Sid> name_sid;
    core::CowArray<Sid> qname_sid;
    core::CowArray<graph::NodeKind> kind;
    core::CowArray<std::uint8_t> lang;
    /// The path, interned.
    core::CowArray<Sid> file;
    core::CowArray<std::uint32_t> start_byte;
    core::CowArray<std::uint32_t> end_byte;
    core::CowArray<std::uint32_t> start_line;
    core::CowArray<std::uint32_t> end_line;
    /// The enclosing definition's row, or kNoRow.
    core::CowArray<Row> parent;
    core::CowArray<std::uint64_t> node_id;
    core::CowArray<Sid> doc_sid;
    core::CowArray<float> pr_score;
    core::CowArray<std::uint8_t> flags;
    /// The first 8 digits of the row's handle (extract::SymbolKey): finds a symbol by its
    /// handle, and two whose handles start alike, without hashing every key.
    core::CowArray<std::uint32_t> key_prefix;

    static constexpr Row kNoRow = ~Row{0};

private:
    struct Span {
        Row first = 0;
        Row count = 0;
    };

    std::shared_ptr<core::StringStore> strings_;
    std::vector<std::string> languages_;
    /// Keys view the store's bytes, which never move.
    ankerl::unordered_dense::map<std::string_view, Span, XxHash, std::equal_to<>> by_file_;
    std::size_t live_ = 0;
};

/// Flags a path earns from its spelling alone (test, vendored).
std::uint8_t path_flags(std::string_view path);

} // namespace ulsp::analysis::index

#endif // ULSP_ANALYSIS_INDEX_SYMBOL_TABLE_HPP
