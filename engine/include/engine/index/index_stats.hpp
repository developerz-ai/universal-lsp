// What a snapshot holds, counted once for every front-end that reports it
// (`ulsp status --json`, the MCP `status` tool): files, symbols and edges,
// per language how many files have parse errors, were not parsed (too large,
// minified, binary) or failed extraction — and which failed, and why.
#ifndef ULSP_ENGINE_INDEX_INDEX_STATS_HPP
#define ULSP_ENGINE_INDEX_INDEX_STATS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace ulsp::indexer {

struct LanguageStats {
    std::size_t files = 0;
    std::size_t symbols = 0;
    /// Parsed, with syntax errors in the tree.
    std::size_t parse_errors = 0;
    /// Not parsed on purpose (FileFacts::skip says why).
    std::size_t unparsed = 0;
    /// Extraction threw; indexed as a file node without symbols.
    std::size_t failed = 0;
};

struct FailedFile {
    std::string path;
    std::string reason;
};

struct IndexStats {
    std::size_t files = 0;
    std::size_t symbols = 0;
    std::size_t edges = 0;
    std::size_t parse_errors = 0;
    std::size_t unparsed = 0;
    std::size_t failed = 0;
    /// By language id; resolver config files (tsconfig.json, go.mod) under "config".
    std::map<std::string, LanguageStats> languages;
    /// Every failed file, by path.
    std::vector<FailedFile> failures;
};

IndexStats index_stats(const IndexSnapshot& snap);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_INDEX_STATS_HPP
