// clangd-dex-style name index. Each name contributes the trigrams of its
// normalized spelling plus segment-head trigrams — sequences where each next
// character is either the following one or the head of the next segment
// (camel, snake, digit boundaries) — so `pcon` and `parcon` both find
// `parseConfig`. One- and two-character tokens cover short queries.
//
// Postings are sorted row ids, delta + varint coded in blocks of 128 with a
// skip entry per block; intersection decodes the shortest list and gallops
// the others through their skips.
#ifndef ULSP_ANALYSIS_SEARCH_TRIGRAM_HPP
#define ULSP_ANALYSIS_SEARCH_TRIGRAM_HPP

#include "analysis/support/bytes.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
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

private:
    struct Skip {
        std::uint32_t first = 0;
        std::uint32_t offset = 0;
    };

    struct Postings {
        std::vector<std::uint8_t> bytes;
        std::vector<Skip> skips;
        std::uint32_t count = 0;
    };

    class Cursor;

    const Postings* find(std::uint32_t token) const;

    FlatMap<std::uint32_t, std::vector<std::uint32_t>> raw_;
    FlatMap<std::uint32_t, Postings> postings_;
    bool finished_ = false;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_TRIGRAM_HPP
