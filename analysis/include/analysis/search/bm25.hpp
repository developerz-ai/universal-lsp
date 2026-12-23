// BM25 over what a symbol is called and where it lives: identifier subwords
// (weighted x3), qualified-name parents, path segments and the head of its
// doc comment, all stemmed (query_parse::stem). This is what answers "where
// is the config loaded" with `loadConfig` when no name was typed.
//
// Statistics (document frequency, average length) are of the indexes asked
// together: one, or one and the rows appended since it was built.
//
// A term's postings are (row gap, frequency) varint pairs, in memory exactly
// as they are saved: rows of one file are neighbours, so a path segment's
// list is a run of one-byte gaps. A query adds each term's contributions
// into one float per row (a per-thread array, kept between queries), then
// keeps the best k in a bounded heap: no map of every matching row.
#ifndef ULSP_ANALYSIS_SEARCH_BM25_HPP
#define ULSP_ANALYSIS_SEARCH_BM25_HPP

#include "analysis/support/bytes.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::search {

struct Bm25Doc {
    std::string_view name;
    std::string_view qualified_name;
    std::string_view path;
    std::string_view doc_head;
};

class Bm25Index {
public:
    /// Rows must be added in increasing order.
    void add(std::uint32_t row, const Bm25Doc& doc);
    void finish();

    struct Hit {
        std::uint32_t row = 0;
        float score = 0;
    };

    struct Scores {
        /// The k best rows (of those `only` takes), best first; equal scores, higher row
        /// first.
        std::vector<Hit> best;
        /// The score of each row asked for, in the order asked (0: no term matches).
        std::vector<float> of;
        /// The best score over every row.
        float max = 0;
    };

    /// Scores the rows matching any term, as query_parse produced them:
    /// the `k` best, and whatever each of `rows` scored.
    Scores score(std::span<const std::string> terms, std::size_t k,
                 std::span<const std::uint32_t> rows) const {
        const Part self{this, 0};
        return score(std::span(&self, 1), terms, k, rows);
    }

    /// An index and the row its row 0 is.
    struct Part {
        const Bm25Index* index = nullptr;
        std::uint32_t first = 0;
    };

    /// The same over several indexes, none of whose rows overlap, with the
    /// statistics of all their documents.
    static Scores score(std::span<const Part> parts, std::span<const std::string> terms,
                        std::size_t k, std::span<const std::uint32_t> rows,
                        const std::function<bool(std::uint32_t)>& only = nullptr);

    /// How much a stemmed term tells one row of them from another, in (0, 1]: the more
    /// the fewer rows have it, and the fewer doc comments say it. `up` is in few names,
    /// but people write it all the time.
    static float rarity(std::span<const Part> parts, std::string_view term);

    /// Whether some row of them has the stemmed term.
    static bool holds(std::span<const Part> parts, std::string_view term);

    /// Bytes of score array the calling thread holds between queries.
    static std::size_t scratch_bytes() noexcept;

    /// The index as bytes, and back (what a cache persists).
    void save(BytesOut& out) const;
    void load(BytesIn& in, std::size_t table_rows);

private:
    struct List {
        /// (row gap, frequency) varint pairs; the first gap is the row.
        std::vector<std::uint8_t> bytes;
        std::uint32_t count = 0;
        std::uint32_t last = 0;
        /// How many of the rows say the term in their doc comment.
        std::uint32_t said = 0;
    };

    /// Derives what scoring needs from lengths: their sum, and the length
    /// part of the BM25 denominator for every length there is.
    void freeze();
    /// That part, for lengths up to `longest` when they average `average`.
    static std::vector<double> length_norm(std::size_t longest, double average);

    StringMap<List> postings_;
    /// The path of the last document added and its terms' slots in postings_.
    std::string path_;
    std::vector<std::uint32_t> path_terms_;
    std::vector<std::uint16_t> length_;
    /// k1 * (1 - b + b * length / average), by document length.
    std::vector<double> length_norm_;
    double total_length_ = 0;
    std::uint32_t docs_ = 0;
    /// Of them, those with a doc comment.
    std::uint32_t commented_ = 0;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_BM25_HPP
