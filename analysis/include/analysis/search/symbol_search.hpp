// Symbol search over a settled SymbolTable: the query is parsed (names,
// qualified names, a path, BM25 terms), candidates come from the prefix
// array, the trigram index (AND, then a some-of fallback for typos) and BM25,
// and every candidate is scored once by rank::score. Results are
// deterministic: ties break by row.
//
// Immutable once built; build a new one after the table changes.
#ifndef ULSP_ANALYSIS_SEARCH_SYMBOL_SEARCH_HPP
#define ULSP_ANALYSIS_SEARCH_SYMBOL_SEARCH_HPP

#include "analysis/index/symbol_table.hpp"
#include "analysis/search/bm25.hpp"
#include "analysis/search/prefix.hpp"
#include "analysis/search/trigram.hpp"

#include <string_view>
#include <vector>

namespace ulsp::analysis::search {

struct SearchOptions {
    std::size_t limit = 10;
    /// The file the caller is looking at: ranks its neighbourhood higher.
    std::string_view focus_path;
};

struct Hit {
    index::Row row = 0;
    float score = 0;
};

class SymbolSearch {
public:
    /// `table` must outlive the search and stay unmodified while it is used.
    explicit SymbolSearch(const index::SymbolTable& table);
    /// The search `save()` wrote for this same table, without rebuilding it.
    /// Throws InvariantError when the bytes are malformed or of another table.
    SymbolSearch(const index::SymbolTable& table, std::string_view saved);

    /// The name index alone out of what `save()` wrote for this same table: an
    /// exact lookup needs no trigrams and no BM25. Throws as the constructor
    /// does, but for damage in the parts it steps over.
    static PrefixIndex saved_names(const index::SymbolTable& table, std::string_view saved);

    /// Everything the constructor built, as bytes (what a cache persists).
    std::string save() const;

    std::vector<Hit> search(std::string_view query, const SearchOptions& options = {}) const;

    /// Rows named exactly `name` (normalized comparison).
    std::vector<index::Row> exact(std::string_view name) const { return prefix_.exact(name); }

private:
    void name_candidates(std::string_view token, FlatMap<index::Row, float>& out) const;

    const index::SymbolTable& table_;
    TrigramIndex trigrams_;
    PrefixIndex prefix_;
    Bm25Index bm25_;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_SYMBOL_SEARCH_HPP
