// What `explore` shows for a query: the query split into terms server-side
// (agents send natural language as often as names), lexical seeds from those
// terms, then a random walk with restart over the dependency graph from the
// seeds so the symbols around the named ones rank too (codegraph's RWR
// seeded from lexical hits). Pure over one snapshot.
#ifndef ULSP_ENGINE_INDEX_EXPLORE_RANK_HPP
#define ULSP_ENGINE_INDEX_EXPLORE_RANK_HPP

#include "engine/index/queries.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct QueryTerm {
    enum class Kind : std::uint8_t {
        handle,    // #a1b2c3
        path,      // src/a.ts (contains '/', or a known file)
        qualified, // A.b, A::b
        name,      // an identifier
    };

    Kind kind = Kind::name;
    std::string text;
};

/// Identifier-like terms of `query`, in order, deduplicated; English filler
/// words dropped. `parseConfig()`, `` `Store` ``, `src/a.ts:12` all reduce
/// to their name or path.
std::vector<QueryTerm> query_terms(std::string_view query);

struct RankedSymbol {
    Row row = 0;
    double score = 0;
    /// A query term named it exactly (or by handle): it gets a blast-radius line.
    bool named = false;
};

struct ExploreRanking {
    std::vector<RankedSymbol> symbols; // best first
    std::vector<QueryTerm> terms;
    /// Terms that matched nothing exactly (`search` may still have hits).
    std::vector<std::string> unmatched;
};

/// At most `limit` symbols, best first, named ones ahead of walked ones.
ExploreRanking rank_for_explore(const IndexSnapshot& snap, std::string_view query,
                                std::size_t limit);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_EXPLORE_RANK_HPP
