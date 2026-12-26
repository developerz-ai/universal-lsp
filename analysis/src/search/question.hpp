// How well a definition answers a question asked in words ("how are letters
// dropped when they go stale?"): the share of the question's words it answers to,
// a rare word counting more than a common one. A word is answered by the
// definition's name first (`drop_stale`), then by what holds it (`LetterTable`),
// its doc comment and its path, in the inflection or abbreviation the code has
// (dropped / drop, connection / conn). What they say of one word adds up, and a doc
// comment with several of the words in it says them of one thing: nearly a name.
//
// A name that equals one word of a question is no answer by itself: `letters` in
// a YAML file is not what drops them.
#ifndef ULSP_ANALYSIS_SRC_SEARCH_QUESTION_HPP
#define ULSP_ANALYSIS_SRC_SEARCH_QUESTION_HPP

#include "analysis/index/symbol_table.hpp"
#include "analysis/search/bm25.hpp"

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::search {

/// A stem without the consonant its inflection doubled: skipped, skip -> skip.
std::string root(std::string_view stemmed);

/// How much `word` is `asked` (both roots): 1 the same, less when one starts the
/// other (allocator / allocate, connection / conn), 0 otherwise.
float same_word(std::string_view asked, std::string_view word) noexcept;

/// The words of the lists in a question (`Node, Deno or Bun`), stemmed, each with how many
/// things its list has. They are examples of one thing, and count as one word together.
std::vector<std::pair<std::string, std::size_t>> listed(std::string_view query);

class Question {
public:
    /// `terms`: ParsedQuery::terms of `query`. `index`: of the rows searched, which are
    /// `table`'s.
    Question(std::string_view query, const std::vector<std::string>& terms,
             std::span<const Bm25Index::Part> index, const index::SymbolTable& table);

    /// The roots asked for, each once: what a candidate's name may contain.
    const std::vector<std::string>& roots() const noexcept { return roots_; }

    /// The part of the question one of its roots is, in [0, 1].
    float share(std::string_view asked) const noexcept;

    /// What a row has of the question.
    struct Answer {
        float covered = 0; // in [0, 1]; 0 when the row answers to no word
        /// How many of the words it has in its name, its holder's or its doc comment. The
        /// path is every other definition's of the file too.
        std::size_t words = 0;
        bool named = false; // one of them is in its own name
    };

    Answer answer(index::Row row);

private:
    const index::SymbolTable& table_;
    index::DocReader docs_;
    std::vector<std::string> roots_;
    std::vector<float> weights_; // of roots_, summing to 1
    std::vector<float> in_doc_;  // of roots_: how well the row asked about says each
    // Every definition of a file has its path: split once per file.
    std::string path_;
    std::vector<std::string> path_words_;
};

/// Whether the question names the file a data key or vendored code is in: its
/// language, its base name's words, or the vendored directory's; a document is named by
/// being asked for as one.
bool names_file(const std::vector<std::string>& terms, const index::SymbolTable& table,
                index::Row row);

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SRC_SEARCH_QUESTION_HPP
