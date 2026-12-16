// clangd-dex-style name index. Each name contributes the trigrams of its
// normalized spelling plus segment-head trigrams — sequences where each next
// character is either the following one or the head of the next segment
// (camel, snake, digit boundaries) — so `pcon` and `parcon` both find
// `parseConfig`. One- and two-character tokens cover short queries.
//
// Postings are sorted row ids, delta + varint coded in blocks of 128 with a
// skip entry per block. They are coded as rows are added (no raw row lists),
// and a finished index is six flat arrays — tokens ascending, every list's
// skips and bytes end to end — so a token costs 20 bytes, not two heap blocks.
// Intersection is a leapfrog join, shortest list leading: each list gallops
// through its skips, decodes a block at a time, and the join stops at `limit`.
#ifndef ULSP_ANALYSIS_SEARCH_TRIGRAM_HPP
#define ULSP_ANALYSIS_SEARCH_TRIGRAM_HPP

#include "analysis/support/bytes.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::search {

class TrigramIndex {
public:
    /// Rows must be added in increasing order.
    void add(std::uint32_t row, std::string_view name);
    /// Freezes the raw lists into coded postings; add() after this throws.
    void finish();

    /// Rows whose name has every query token (AND); at most `limit`, in row order.
    std::vector<std::uint32_t> all_of(std::string_view query, std::size_t limit) const;
    /// Rows sharing at least `min_shared` of the query's trigrams, the
    /// `limit` sharing most, in row order: the typo fallback. `rows` is the
    /// row count (for a dense counter).
    std::vector<std::uint32_t> some_of(std::string_view query, std::size_t min_shared,
                                       std::uint32_t rows, std::size_t limit) const;
    /// The query's distinct tokens (trigrams, or one short token).
    static std::vector<std::uint32_t> query_tokens(std::string_view query);
    /// A name's tokens, as add() indexes them.
    static std::vector<std::uint32_t> name_tokens(std::string_view name);

    std::size_t memory_bytes() const noexcept;

    /// A finished index as bytes, and back (what a cache persists).
    void save(BytesOut& out) const;
    void load(BytesIn& in, std::size_t table_rows);
    /// Steps over a saved index without checking or keeping its postings.
    static void skip(BytesIn& in);

private:
    struct Skip {
        std::uint32_t first = 0;
        std::uint32_t offset = 0;
    };

    /// One token's list while rows are still being added.
    struct Building {
        std::vector<std::uint8_t> bytes;
        std::vector<Skip> skips;
        std::uint32_t count = 0;
        std::uint32_t last = 0;
    };

    /// One token's finished list: a view into skips_ and bytes_.
    struct List {
        const Skip* skips = nullptr;
        const std::uint8_t* bytes = nullptr;
        std::uint32_t count = 0;
    };

    class Cursor;

    /// The token's list; count 0 when no name has it.
    List find(std::uint32_t token) const;
    /// Tokens must be appended in ascending order.
    void append(std::uint32_t token, std::uint32_t count, std::span<const Skip> skips,
                std::string_view bytes);

    FlatMap<std::uint32_t, Building> building_;
    std::vector<std::uint32_t> tokens_;
    std::vector<std::uint32_t> counts_;
    /// Where token i's skips and bytes start; one more entry than tokens.
    std::vector<std::uint32_t> skip_at_{0};
    std::vector<std::uint64_t> byte_at_{0};
    std::vector<Skip> skips_;
    std::vector<std::uint8_t> bytes_;
    bool finished_ = false;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_TRIGRAM_HPP
