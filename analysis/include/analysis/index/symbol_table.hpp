// Every definition in the workspace as one row of struct-of-arrays columns.
// The graph holds topology only; names, positions, hashes and scores live
// here, where search scans them column by column.
//
// Rows are append-only: removing a file tombstones its rows (symbol_flags::dead) and
// a search index built afterwards skips them. Build the search index from a
// settled table; the table itself is mutated on the workspace Strand only.
#ifndef ULSP_ANALYSIS_INDEX_SYMBOL_TABLE_HPP
#define ULSP_ANALYSIS_INDEX_SYMBOL_TABLE_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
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

class SymbolTable {
public:
    /// Appends `facts`' definitions. `text` (may be empty) feeds the body and
    /// signature hashes and the doc head; `nodes` (may be empty) is the graph
    /// node of each definition, in defs order. Replaces an earlier add of
    /// the same path.
    void add_file(std::string_view path, const extract::FileFacts& facts, std::string_view text,
                  std::span<const std::uint64_t> nodes);
    void remove_file(std::string_view path);

    /// Sets the columns add_file derives from the file's text (doc head, body
    /// and signature hashes) for a row added without it: the engine cache
    /// restores a table from FileFacts and these, never re-reading sources.
    void set_text_digest(Row r, std::string_view doc_head, std::uint64_t body,
                         std::uint64_t signature);

    std::size_t size() const noexcept { return name_sid.size(); }

    bool live(Row r) const noexcept { return (flags[r] & symbol_flags::dead) == 0; }

    std::string_view name(Row r) const { return strings_.str(name_sid[r]); }

    std::string_view qualified_name(Row r) const { return strings_.str(qname_sid[r]); }

    std::string_view path(Row r) const { return strings_.str(file[r]); }

    std::string_view doc_head(Row r) const { return strings_.str(doc_sid[r]); }

    std::string_view language(Row r) const { return languages_.at(lang[r]); }

    const StringPool& strings() const noexcept { return strings_; }

    /// Rows of one file, in definition order; empty for an unknown path.
    std::span<const Row> rows_of(std::string_view path) const;

    // Columns, one entry per row.
    std::vector<Sid> name_sid;
    std::vector<Sid> qname_sid;
    std::vector<graph::NodeKind> kind;
    std::vector<std::uint8_t> lang;
    /// The path, interned.
    std::vector<Sid> file;
    std::vector<std::uint32_t> start_byte;
    std::vector<std::uint32_t> end_byte;
    std::vector<std::uint32_t> start_line;
    std::vector<std::uint32_t> end_line;
    /// The enclosing definition's row, or kNoRow.
    std::vector<Row> parent;
    std::vector<std::uint64_t> node_id;
    std::vector<std::uint64_t> body_xxh3;
    std::vector<std::uint64_t> sig_xxh3;
    std::vector<Sid> doc_sid;
    std::vector<float> pr_score;
    std::vector<std::uint8_t> flags;

    static constexpr Row kNoRow = ~Row{0};

private:
    StringPool strings_;
    std::vector<std::string> languages_;
    StringMap<std::vector<Row>> by_file_;
};

/// Flags a path earns from its spelling alone (test, vendored).
std::uint8_t path_flags(std::string_view path);

} // namespace ulsp::analysis::index

#endif // ULSP_ANALYSIS_INDEX_SYMBOL_TABLE_HPP
