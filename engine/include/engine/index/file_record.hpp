// What the indexer keeps per file. `Extracted` is a pure function of (bytes,
// language): shared by every file with that content, keyed by FactsKey, and
// what the engine cache persists so a warm start never re-parses. `FileRecord`
// is one live file of one workspace: its extraction plus the graph nodes that
// stand for it. Both are immutable once published; a change replaces them.
#ifndef ULSP_ENGINE_INDEX_FILE_RECORD_HPP
#define ULSP_ENGINE_INDEX_FILE_RECORD_HPP

#include "analysis/extract/facts_cache.hpp"
#include "analysis/extract/file_facts.hpp"
#include "engine/core/hash.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// What SymbolTable::add_file derives from a definition's text.
struct DefDigest {
    std::string doc_head;
    std::uint64_t body = 0;
    std::uint64_t signature = 0;

    friend bool operator==(const DefDigest&, const DefDigest&) = default;
};

struct Extracted {
    analysis::extract::FactsKey key;
    analysis::extract::FileFacts facts;
    /// One per definition, in defs order.
    std::vector<DefDigest> digests;
    /// Why extracting this file failed: the job caught the error, so the file
    /// is a file node with no definitions and the rest of the index goes on.
    /// Empty when extraction succeeded.
    std::string failure;
};

struct FileRecord {
    std::string path;
    core::Hash128 content;
    /// Language id of a source file, empty for a config record. Lets LSP
    /// navigation reject a same-name match from an unrelated language without
    /// opening the indexed file. Mirrors StoredFile::language.
    std::string language;
    /// Null for a resolver config file (tsconfig.json, go.mod, ...).
    std::shared_ptr<const Extracted> extracted;
    /// The config document's text; empty for a source file.
    std::string config;
    std::uint64_t file_node = 0;
    /// One per definition, in defs order.
    std::vector<std::uint64_t> def_nodes;

    bool is_config() const noexcept { return extracted == nullptr; }
};

using RecordPtr = std::shared_ptr<const FileRecord>;

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_FILE_RECORD_HPP
