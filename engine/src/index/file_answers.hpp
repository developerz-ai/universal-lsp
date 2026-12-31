// What answers a question about a file that it names: the definitions of the file that write the
// most of what is asked.
//
// `hierarchy.cpp incomingCalls`: the name stands there in a string, and no definition is called so.
// The search knows names, paths and comments, so it answers with what is called nearly like that
// somewhere else. Where a file is named its text is read, code, strings and comments.
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_ANSWERS_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_ANSWERS_HPP

#include "engine/index/explore_rank.hpp"
#include "engine/index/index_snapshot.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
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

class FileAnswers {
public:
    using Row = analysis::index::Row;

    /// Reads `files` under `root`, 2 MiB of them and the first whatever its size. One that is not
    /// on disk what was indexed is passed over: nobody knows which of its lines are whose. What
    /// follows is of those that were read: unsearched() has the others.
    FileAnswers(const IndexSnapshot& snap, const std::filesystem::path& root,
                std::span<const std::uint32_t> files, AskedText asked);

    const std::vector<UnsearchedFile>& unsearched() const noexcept { return unsearched_; }

    struct Answer {
        Row row = 0;
        double share = 0; // of what the best one has
    };

    /// At most `most`, best first, each at least half as good as the first.
    std::vector<Answer> best(std::size_t most) const;

    /// The lines of `row`, 1-based and ascending, that have the most of what is asked: three at
    /// most, none when it has nothing.
    std::vector<std::uint32_t> lines_of(Row row) const;

    struct Place {
        std::uint32_t file = 0;
        std::uint32_t line = 0; // 1-based
    };

    /// Where the files write `word` first, as it is typed.
    std::optional<Place> first(std::string_view word) const;

    /// Where they say `word` first: as it is typed, or, where each word in it stands there in some
    /// inflection, the first of those.
    std::optional<Place> said_at(std::string_view word) const;

private:
    /// What one definition has of what is asked.
    struct Told {
        double score = 0;
        std::map<std::uint32_t, double> lines; // what each line is worth
    };

    /// `word`: an index into asked_.exact, and behind those into asked_.words.
    struct Hit {
        Row row = 0;
        std::uint32_t line = 0; // 1-based
        std::size_t word = 0;
        bool above = false; // in a comment or an attribute over the definition

        friend auto operator<=>(const Hit&, const Hit&) = default;
    };

    struct Text;

    std::vector<Text> read(const IndexSnapshot& snap, const std::filesystem::path& root,
                           std::span<const std::uint32_t> files);
    void find_exact(std::span<const Text> texts);
    void find_words(std::span<const Text> texts);
    void weigh(const IndexSnapshot& snap, std::size_t definitions);

    AskedText asked_;
    std::vector<UnsearchedFile> unsearched_;
    std::vector<Hit> hits_;
    std::vector<std::optional<Place>> first_; // of asked_.exact
    std::vector<std::optional<Place>> said_;  // of asked_.words, a definition's or not
    std::map<Row, Told> told_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_ANSWERS_HPP
