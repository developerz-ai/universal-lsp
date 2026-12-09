// BM25 over what a symbol is called and where it lives: identifier subwords
// (weighted x3), qualified-name parents, path segments and the head of its
// doc comment, all stemmed (query_parse::stem). This is what answers "where
// is the config loaded" with `loadConfig` when no name was typed.
//
// Statistics (document frequency, average length) are per index, i.e. per
// workspace build.
#ifndef ULSP_ANALYSIS_SEARCH_BM25_HPP
#define ULSP_ANALYSIS_SEARCH_BM25_HPP

#include "analysis/support/bytes.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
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

    /// row -> score for rows matching any term; terms as query_parse produced them.
    FlatMap<std::uint32_t, float> score(std::span<const std::string> terms) const;

    /// The index as bytes, and back (what a cache persists).
    void save(BytesOut& out) const;
    void load(BytesIn& in, std::size_t table_rows);

private:
    struct Posting {
        std::uint32_t row = 0;
        std::uint16_t tf = 0;
    };

    StringMap<std::vector<Posting>> postings_;
    std::vector<std::uint16_t> length_;
    double total_length_ = 0;
    std::uint32_t docs_ = 0;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_BM25_HPP
