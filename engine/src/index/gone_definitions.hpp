// The definitions that a diff takes away (engine/index/gone.hpp): read from the text of each file
// before it, and held against what the index has of the file.
#ifndef ULSP_ENGINE_SRC_INDEX_GONE_DEFINITIONS_HPP
#define ULSP_ENGINE_SRC_INDEX_GONE_DEFINITIONS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/queries.hpp"
#include "index/diff_lines.hpp"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// A file of a diff as it was before it.
struct EarlierFile {
    std::string path; // that it had then
    std::string now;  // that it has since; "" where the diff deletes it
    EarlierText text;
};

struct GoneFrom {
    /// By path, then line, each with its uses. One that has moved, and that nothing asks for where
    /// it was, is not among them.
    std::vector<GoneDefinition> definitions;
    /// Files that were not read, for the time was over.
    std::size_t unread = 0;
};

/// What of `files` is gone. `root`: where the workspace is.
GoneFrom gone_from(const IndexSnapshot& snap, const std::filesystem::path& root,
                   std::span<const EarlierFile> files, const DiffAsk& ask);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_GONE_DEFINITIONS_HPP
