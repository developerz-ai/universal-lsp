// Symbol search over a settled SymbolTable: the query is parsed (names,
// qualified names, a path, BM25 terms), candidates come from the prefix
// array, the trigram index (AND, then a some-of fallback for typos) and BM25,
// and every candidate is scored once by rank::score. Names typed are answered
// by how a definition's name holds them first (search::Match): the name itself, what
// starts with it, has it as a word, has it anywhere. A question in words is
// matched by how much of it a definition answers, not by one of its words being
// a name (src/search/question.hpp). Results are deterministic: ties break by row.
//
// Immutable once built. A later version of the table (rows appended, rows
// tombstoned) does not need a new index of every row: it shares the one of
// the version before and indexes what was appended since, so the first search
// after a save costs what the save changed. Until every row is indexed anew, the
// statistics of the text ranking count the tombstoned ones too.
#ifndef ULSP_ANALYSIS_SEARCH_SYMBOL_SEARCH_HPP
#define ULSP_ANALYSIS_SEARCH_SYMBOL_SEARCH_HPP

#include "analysis/index/symbol_table.hpp"
#include "analysis/search/bm25.hpp"
#include "analysis/search/prefix.hpp"
#include "analysis/search/query_parse.hpp"
#include "analysis/search/trigram.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::search {

class Question;
class Named;

/// Whether the owner of the code ranks a file below the rest; empty: that is said of none. It
/// must not throw.
using RankedLower = std::function<bool(std::string_view path)>;

struct SearchOptions {
    std::size_t limit = 10;
    /// The file the caller is looking at: ranks its neighbourhood higher.
    std::string_view focus_path;
    /// Only the rows it takes; it must not throw. With it no list of names is cut short for
    /// speed: it chooses among all that match, not among the first few thousand rows.
    std::function<bool(index::Row)> only = nullptr;
    RankedLower lower = nullptr;
};

struct Hit {
    index::Row row = 0;
    float score = 0;
};

class SymbolSearch {
public:
    /// More live rows than this appended since the shared index was built: a
    /// new one of every row, rather than a second large one beside it.
    static constexpr std::size_t max_added = 8192;

    /// The part versions share: an index of the rows an earlier one had.
    struct Part;
    using Shared = std::shared_ptr<const Part>;

    /// `table` must outlive the search and stay unmodified while it is used.
    explicit SymbolSearch(const index::SymbolTable& table);
    /// The search of `table` over what a search of an earlier version of it shares
    /// (`shared()`): the rows that one had are the same here but for tombstones.
    SymbolSearch(const index::SymbolTable& table, Shared earlier);
    /// The search `save()` wrote for this table or an earlier version of it, without
    /// rebuilding it. Throws InvariantError when the bytes are malformed or of a
    /// table that this one does not continue.
    SymbolSearch(const index::SymbolTable& table, std::string_view saved);

    /// The names of the rows the saved search covers, sorted.
    struct SavedNames {
        PrefixIndex names;
        /// They are rows [0, rows).
        index::Row rows = 0;
    };

    /// The name index alone out of what `save()` wrote for `table` or an earlier
    /// version: an exact lookup needs no trigrams and no BM25. Throws as the
    /// constructor does, but for damage in the parts it steps over.
    static SavedNames saved_names(const index::SymbolTable& table, std::string_view saved);

    /// An index of every row of the table, as bytes (what a cache persists).
    static std::string save(const index::SymbolTable& table);

    std::vector<Hit> search(std::string_view query, const SearchOptions& options = {}) const;

    /// parse_query, read with the index at hand. Two words are two names when each is a
    /// type's or a function's here (`open close`), or when the code has neither as a word
    /// (`ses man`); else a topic (`session manager`, `certificate pinning`), a question.
    ParsedQuery read(std::string_view query) const;

    /// Code the query names otherwise than by its name: words that are it when written as
    /// one (`session manager` is SessionManager, session_manager or sessionManager), or the
    /// path of a route.
    struct Joined {
        index::Row row = 0;
        /// It is all the query says, and leads whatever else is found. Else a longer
        /// question has it: a type or a function (a variable called like two of its words
        /// is chance), which what answers more of the question may precede.
        bool whole = false;
    };

    /// Best first, at most 8, routes before the rest.
    std::vector<Joined> joined(const ParsedQuery& query, const RankedLower& lower = nullptr) const;

    /// What the place of a definition says of it as an answer.
    struct Place {
        /// Someone else's code, or beside code, and the query does not name its file.
        bool unasked = false;
        /// In a file its owner ranks lower, and the query has no path of it.
        bool lowered = false;
        /// rank::Features::penalty.
        float penalty = 1;
    };

    /// `question`: what is asked is what the definition does, not its name.
    Place place(const ParsedQuery& query, index::Row row, bool question,
                const RankedLower& lower) const;

    /// Orders rows the query names equally well: how much a definition is used, what kind it
    /// is, where it stands. What is ranked lower comes after all the rest.
    void best_first(const ParsedQuery& query, std::vector<index::Row>& rows,
                    const RankedLower& lower) const;

    /// The words of the query, or the names in it, that nothing here is called, contains
    /// or mentions, nor is spelled like but for a slip in a name of 6 letters or more.
    /// `all`: that goes for everything asked, so whatever search() finds is a guess.
    struct Unknown {
        std::vector<std::string> words;
        bool all = false;
    };

    Unknown unknown(const ParsedQuery& query) const;

    /// Live rows named exactly `name` (normalized comparison).
    std::vector<index::Row> exact(std::string_view name) const;

    /// Calls `found(row, edits)` for each live row whose name is `name` but for a slip or
    /// two (PrefixIndex::near_names).
    void near_names(std::string_view name, std::size_t edits,
                    const std::function<void(index::Row row, std::size_t edits)>& found) const;

    const Shared& shared() const noexcept { return base_; }

    /// Rows `index` covers: [0, that).
    static index::Row rows_of(const Part& index) noexcept;
    /// Rows a search of the saved bytes shares with `table`; throws as the constructor does.
    static index::Row saved_rows(const index::SymbolTable& table, std::string_view saved);
    /// Rows indexed for this version alone: what making it cost.
    std::size_t added_rows() const noexcept;

private:
    static Shared build(const index::SymbolTable& table, index::Row first);
    static Shared load(const index::SymbolTable& table, std::string_view saved);
    /// `base_` is set: indexes the rows after it, or all of them when they are too many.
    void add_rest();
    /// Calls `fn(part)` for each part there is.
    template <class Fn>
    void each_part(Fn&& fn) const;
    /// The rows whose name matches `token`. `whole`: every one of them, not the first some
    /// thousand. `asked`: for a question, where how a name holds it is no matter.
    void name_candidates(std::string_view token, bool whole, bool asked,
                         FlatMap<index::Row, Named>& out) const;
    /// The rows that are the operator `asked`, those of its owner first; of a destructor or a
    /// conversion that nothing is, what its words name.
    void operator_candidates(const extract::AskedOperator& asked, bool whole, bool question,
                             FlatMap<index::Row, Named>& out) const;
    std::vector<index::Row> operators(std::string_view name) const;
    /// The routes whose path the query has, those that fit it best.
    std::vector<Joined> routes(const ParsedQuery& query, const RankedLower& lower) const;

    /// A live type or function named exactly `name`.
    bool names_code(std::string_view name) const;
    /// Whether a name in a question is no more than one of its words: what is called so is
    /// spelled otherwise, and all of it is a test's or someone else's.
    bool by_chance(const ParsedQuery& query, std::string_view name) const;
    /// What unknown() asks of one token: whether it is a name, a part of one, or close
    /// to one.
    bool known(std::string_view token) const;
    /// Some name, holder, path or doc comment has `stemmed` as a word.
    bool mentions(std::string_view stemmed) const;
    /// The rows whose name has a word of the question, scored by how much of the
    /// question they answer.
    void question_candidates(const ParsedQuery& q, Question& question,
                             const std::function<bool(index::Row)>& only,
                             FlatMap<index::Row, Named>& out) const;

    const index::SymbolTable& table_;
    Shared base_;
    /// Of the rows after it; null when there are none.
    Shared added_;
};

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_SYMBOL_SEARCH_HPP
