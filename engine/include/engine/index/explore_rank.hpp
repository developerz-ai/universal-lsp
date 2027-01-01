// What `explore` shows for a query: the query split into terms server-side
// (agents send natural language as often as names), lexical seeds from those
// terms, then a random walk with restart over the dependency graph from the
// seeds so the symbols around the named ones rank too (codegraph's RWR
// seeded from lexical hits). Over one snapshot; of a file that the query names
// the text is read too (engine/src/index/file_answers.hpp).
#ifndef ULSP_ENGINE_INDEX_EXPLORE_RANK_HPP
#define ULSP_ENGINE_INDEX_EXPLORE_RANK_HPP

#include "engine/index/queries.hpp"
#include "engine/index/twin_files.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct QueryTerm {
    enum class Kind : std::uint8_t {
        handle,    // #a1b2c3
        path,      // src/a.ts (contains '/', or a known file)
        qualified, // A.b, A::b, src/a.ts:b
        name,      // an identifier
    };

    Kind kind = Kind::name;
    std::string text;
};

/// Identifier-like terms of `query`, in order, deduplicated; English filler
/// words dropped. `parseConfig()`, `` `Store` ``, `src/a.ts:12` all reduce
/// to their name or path.
std::vector<QueryTerm> query_terms(std::string_view query);

/// A definition of more lines than this is shown in parts.
inline constexpr std::uint32_t whole_body_lines = 60;

struct RankedSymbol {
    Row row = 0;
    double score = 0;
    /// What the query is about: a term named it (or its handle), or it is one of the
    /// best answers to a question that names nothing. It gets a blast-radius line.
    bool named = false;
    /// A heading, a snippet of a document or a config key (analysis::index::beside_code):
    /// shown after the code that answers.
    bool beside = false;
    /// 1-based, ascending: where it writes what the query asks for beside its name. A long body
    /// is shown around them.
    std::vector<std::uint32_t> lines{};
};

/// A file that a query names and the index has not.
struct AbsentFile {
    std::string path;  // as the query has it
    std::string why{}; // workspace::why_left_out
    /// Indexed files of that name in other places, or in another case; some.
    std::vector<std::uint32_t> called{};
};

/// A file whose text was to be read for what a query asks, and was not: nothing says that it has it
/// not.
struct UnsearchedFile {
    std::uint32_t file = 0;
    /// It is not the text that was indexed. Else the files before it took all that one answer
    /// reads.
    bool changed = false;
};

struct ExploreRanking {
    std::vector<RankedSymbol> symbols; // best first
    std::vector<QueryTerm> terms;
    /// Terms that matched nothing exactly (`search` may still have hits).
    std::vector<std::string> unmatched;

    /// A name or a path that no symbol has, in the text of a file the query names.
    struct Written {
        std::string what;
        std::uint32_t file = 0;
        std::uint32_t line = 0; // 1-based, the first one
    };

    /// Those are in no other list of what was not found.
    std::vector<Written> written;
    /// Where the query names files without a symbol: where they first write what else it has, a
    /// plain word of a question too.
    std::vector<Written> said;
    /// The files that a path in the query names, ascending. Where there are some and no `symbols`,
    /// none of them defines any, and nothing else was asked for.
    std::vector<std::uint32_t> files;
    /// The files the query names that the index has not. Where there are some and no `symbols`, it
    /// names nothing else that is here.
    std::vector<AbsentFile> absent;
    /// Of the files the query is about, those that `written`, `unmatched` and `unknown` say nothing
    /// of.
    std::vector<UnsearchedFile> unsearched;
    /// The query asks in words: `pool` in it is what it is about, not a name.
    bool question = false;
    /// Words asked for that no name, no path and no doc comment here has (SymbolSearch::unknown),
    /// nor the text of a file that was read for them.
    std::vector<std::string> unknown;
    /// False: no term is known here, nor close to a name. `symbols` are then guesses,
    /// which is no answer.
    bool found = true;
    /// Of a question: files that say again what another one here says. None of their
    /// symbols is in `symbols`, unless a term named it.
    std::vector<TwinFile> twins;
};

/// At most `limit` symbols, best first, named ones ahead of walked ones. `root`: where the files
/// of `snap` are, for the text of those that the query names.
ExploreRanking rank_for_explore(const IndexSnapshot& snap, const std::filesystem::path& root,
                                std::string_view query, std::size_t limit);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_EXPLORE_RANK_HPP
