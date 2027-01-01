// The files that a question names by path, before anything else is read of it. One that the index
// has may be written in many ways (`./src/till.py`, an absolute path); one that it has not is an
// answer of its own, and the words in its path are no names to look for instead.
#ifndef ULSP_ENGINE_SRC_INDEX_ASKED_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_ASKED_FILES_HPP

#include "engine/index/explore_rank.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The files `text` is the path of: that one, or all that end in it (`till.py`) or are in it
/// (`src/shop`).
std::vector<std::uint32_t> files_called(const IndexSnapshot& snap, std::string_view text);

struct AskedFiles {
    /// The query, with each file and directory that the index has spelled as it does, and without
    /// `spaced`.
    std::string query;
    /// The paths of several words, with a space or a bracket in them, that lead to files of the
    /// index, spelled as it does: in quotes (`"app/my tools.py"`), or all of the query. Its words
    /// are no words of the question.
    std::vector<std::string> spaced;
    /// Each once, in the order of the query behind those of several words.
    std::vector<AbsentFile> absent;
};

/// `question`: the query asks in words, where `node.js` is no file unless there is one.
AskedFiles asked_files(const IndexSnapshot& snap, const std::filesystem::path& root,
                       std::string_view query, bool question);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ASKED_FILES_HPP
