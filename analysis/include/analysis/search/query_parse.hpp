// What an agent typed, split into what search can use. Agents send bags of
// names (`parseConfig loadFile`), locations (`src/app.ts:App.run`,
// `Store::get`) and plain questions ("where is the config loaded?"); the
// server tokenizes, so callers never have to (research.md, agent UX).
#ifndef ULSP_ANALYSIS_SEARCH_QUERY_PARSE_HPP
#define ULSP_ANALYSIS_SEARCH_QUERY_PARSE_HPP

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::search {

struct ParsedQuery {
    /// Identifier-shaped tokens, as typed: `parseConfig`, `get`, `run`, and `empty?` when it
    /// is all there is. The last segment of a qualified token lands here too.
    std::vector<std::string> names;
    /// The names that are plain words (`pool`, not `openPool`): in a question,
    /// English first and a name second.
    std::vector<std::string> words;
    /// Qualified tokens with their separator normalized to `.`: `App.run`. C++ special
    /// callables keep their original spelling.
    std::vector<std::string> qualified;
    /// A path or file name: `src/app.ts`, `app.ts`.
    std::string path;
    /// `POST` of `POST /queues/:name`: `path` is a route's, and this its method.
    std::string method;
    /// Lowercased, stemmed subwords of everything that is not a stopword:
    /// the BM25 terms.
    std::vector<std::string> terms;

    /// Plain words beside each other, as one name: `sessionmanager` of "where is the
    /// session manager made" (then `managermade`), the most words first.
    struct Joined {
        std::string name; // normalized
        /// It is everything asked for, stopwords aside.
        bool whole = false;
    };

    std::vector<Joined> joined;
    /// The query reads as a sentence, not as code.
    bool question = false;
    /// It is a question for being two plain words that name no code (SymbolSearch::read).
    bool topic = false;
    /// It asks about tests: they are no less of an answer than the code.
    bool tests = false;
};

ParsedQuery parse_query(std::string_view query);

struct CppSpecialName {
    std::string_view spelling;
    std::string_view file;
    std::string_view owner;
    std::string_view leaf;
};

/// Recognize a C++ destructor, operator or conversion prefix, optionally file-qualified.
/// All views borrow the input. `spelling` includes the file and global `::`, if written;
/// `owner` excludes those and the trailing `::`. Tokenizers consume `spelling.size()`;
/// callers comparing a complete name must first check `spelling == text`.
std::optional<CppSpecialName> cpp_special_name(std::string_view text);

/// `parseHTTPRequest2_v` -> parse, http, request, 2, v (lowercased).
std::vector<std::string> split_identifier(std::string_view identifier);

/// Light suffix stemming shared by indexing and querying: loaded -> load,
/// parses / parse -> pars, entries / entry -> entri.
std::string stem(std::string_view word);

/// Lowercase ASCII letters and digits only: what name matching compares.
std::string normalize(std::string_view identifier);

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_QUERY_PARSE_HPP
