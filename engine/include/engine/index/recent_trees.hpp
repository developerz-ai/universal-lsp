// The parse trees of the files a workspace re-extracted most recently, so the
// next save of the same file reparses incrementally (plan 101 slice 12,
// docs/engine/performance.md: single save -> settled p50 <= 20 ms).
//
// Out-of-editor changes are the default case (docs/engine/filesystem-changes.md):
// an agent rewrites a file on disk and no `didChange` says what moved. The
// edit is recovered here instead, as the old text's common prefix and suffix
// with the new bytes — one TSInputEdit, which is all tree-sitter needs.
//
// The safety net is analysis::parse::InteractiveTree's: a full reparse every
// `full_reparse_every` edits (an incremental reparse is not guaranteed to
// equal a fresh one), and in debug builds a fresh parse compared after every
// incremental one.
//
// Only files that were already indexed come here (an edit), a few at a time:
// a cold index never retains a tree.
#ifndef ULSP_ENGINE_INDEX_RECENT_TREES_HPP
#define ULSP_ENGINE_INDEX_RECENT_TREES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"
#include "engine/index/file_record.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace ulsp::indexer {

/// The one edit that turns `old_text` into `next`: what lies between their
/// common prefix and common suffix (never overlapping), both ends on UTF-8
/// character boundaries of both texts.
analysis::parse::TextEdit edit_between(std::string_view old_text, std::string_view next);

class RecentTrees {
public:
    static constexpr std::size_t default_capacity = 8;
    /// Larger files are parsed and extracted but their tree is not kept: the
    /// retained text and tree would cost more memory than the reparse saves.
    static constexpr std::size_t default_max_bytes = std::size_t{512} << 10;

    explicit RecentTrees(std::size_t capacity = default_capacity,
                         std::size_t max_bytes = default_max_bytes);

    struct Extraction {
        core::Result<analysis::extract::FileFacts> facts;
        /// The tree came from the retained one, reparsed incrementally.
        bool incremental = false;
        bool reused = false;
    };

    /// extract_file_facts(language, bytes, context), reparsing against the
    /// tree this path's previous extraction left when there is one. Thread-safe
    /// across paths; one call per path at a time (an extract batch holds a path
    /// once). Throws what extraction throws; the path's tree is then dropped.
    Extraction extract(const std::string& path, const analysis::parse::Language& language,
                       std::string_view bytes, const analysis::extract::ExtractContext& context,
                       const RecordPtr& previous = {});

    std::size_t size() const;

private:
    struct Entry {
        const analysis::parse::Language* language;
        analysis::parse::InteractiveTree tree;
        std::uint64_t used = 0;
    };

    std::size_t capacity_;
    std::size_t max_bytes_;
    mutable std::mutex mutex_;
    std::map<std::string, Entry, std::less<>> entries_;
    std::uint64_t clock_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_RECENT_TREES_HPP
