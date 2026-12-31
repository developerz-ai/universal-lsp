// The definitions that a diff takes away (engine/index/gone.hpp): read from the text of each file
// before it, and held against what the index has of the file.
#ifndef ULSP_ENGINE_SRC_INDEX_GONE_DEFINITIONS_HPP
#define ULSP_ENGINE_SRC_INDEX_GONE_DEFINITIONS_HPP

#include "engine/index/gone.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/queries.hpp"
#include "index/diff_lines.hpp"

#include <filesystem>
#include <span>
#include <string>

namespace ulsp::indexer {

/// A file of a diff as it was before it.
struct EarlierFile {
    std::string path; // that it had then
    std::string now;  // that it has since; "" where the diff deletes it
    EarlierText text;
};

/// What of `files` is gone, each definition with its uses. One that has moved, and that nothing
/// asks for where it was, is not among them. `root`: where the workspace is.
Gone gone_from(const IndexSnapshot& snap, const std::filesystem::path& root,
               std::span<const EarlierFile> files, const DiffAsk& ask);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_GONE_DEFINITIONS_HPP
