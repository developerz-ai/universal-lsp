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
    /// The query, with each file that the index has spelled as it does.
    std::string query;
    std::vector<AbsentFile> absent; // in the order of the query, each once
};

/// `question`: the query asks in words, where `node.js` is no file unless there is one.
AskedFiles asked_files(const IndexSnapshot& snap, const std::filesystem::path& root,
                       std::string_view query, bool question);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ASKED_FILES_HPP
