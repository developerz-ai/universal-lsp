// What a query asks of the text of a file that it names (index/file_answers.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_ASKED_TEXT_HPP
#define ULSP_ENGINE_SRC_INDEX_ASKED_TEXT_HPP

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// What to look for in a text.
struct AskedText {
    /// As it is typed, whole words: `incomingCalls`, `tokio-rt-worker`, and what is in quotes.
    std::vector<std::string> exact;
    /// The plain words of a question, as stems (analysis::search::stem).
    std::vector<std::string> words;
    /// Of a question: what `exact` has and no text does is asked for by the words in it.
    bool question = false;
};

/// What `query` asks beside the files it names; `called`: what it calls those, as its terms have
/// it (QueryTerm::text).
AskedText asked_text(std::string_view query, std::span<const std::string> called, bool question);

/// Adds the stems of the words in `text` to `to`, each once, without the English that says nothing.
void add_stems(std::vector<std::string>& to, std::string_view text);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ASKED_TEXT_HPP
