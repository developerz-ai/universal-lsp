// How far a scan came (engine/index/name_uses.hpp), for the same question asked again. A name
// that is a common word stands in thousands of files, and all that nothing uses in a repository
// (`map`) are as many names: to parse the files takes longer than an answer may. Without this,
// each call reads the same first ones.
#ifndef ULSP_ENGINE_INDEX_SCAN_PROGRESS_HPP
#define ULSP_ENGINE_INDEX_SCAN_PROGRESS_HPP

#include "engine/core/hash.hpp"
#include "engine/index/name_uses.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// One place that a file added to the answer about `symbol`, an index into those asked about.
struct FoundUse {
    std::size_t symbol = 0;
    std::vector<NameUse> NameUses::*list = nullptr;
    NameUse use;
};

/// Thread-safe. Keeps the files of the question asked last.
class ScanProgress {
public:
    struct Question {
        std::filesystem::path root;
        std::uint64_t epoch = 0;
        core::Hash128 nodes; // of the symbols asked about, in their order
        std::size_t limit = 0;
        bool again = false;
        bool imports_told = false;
        bool strings_count = false;

        friend bool operator==(const Question&, const Question&) = default;
    };

    /// One reading of a file: a page is read for the names of a script, and again for a sheet's.
    struct Reading {
        std::uint32_t file = 0;
        std::uint64_t group = 0; // of languages that share names

        friend auto operator<=>(const Reading&, const Reading&) = default;
    };

    /// What `reading` added to the answer, when the file still holds what was judged and the scan
    /// was done with the same symbols before it (`done`): no place was judged for those.
    std::optional<std::vector<FoundUse>> of(const Question& question, const Reading& reading,
                                            std::string_view text, std::uint64_t done) const;
    void add(const Question& question, const Reading& reading, std::string_view text,
             std::uint64_t done, std::vector<FoundUse> found);

    /// How often a file was read for the question asked last.
    std::size_t files() const;

private:
    struct Judged {
        core::Hash128 text;
        std::uint64_t done = 0;
        std::vector<FoundUse> found;
    };

    mutable std::mutex mutex_;
    Question last_;
    std::map<Reading, Judged> files_;
};

/// The part of a scan that goes on where the last one stopped. Does nothing for a scan that has
/// no `NameScan::progress`, or leaves files or places out: what it did not judge would be missing
/// from the answer to who wants all of it.
class ResumedScan {
public:
    ResumedScan(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                const NameScan& scan);

    /// What follows is about the names of the languages `group`.
    void begin(std::string_view group);

    /// What `file` is known to add; nothing when it has to be judged, which this begins.
    std::optional<std::vector<FoundUse>> enter(std::uint32_t file, std::string_view text);

    /// The file entered last adds `use`.
    void found(FoundUse use);

    /// Nothing more is looked for of `symbol`.
    void done_with(std::size_t symbol);

    /// The file entered last was judged to its end.
    void leave(std::uint32_t file, std::string_view text);

private:
    ScanProgress* progress_;
    ScanProgress::Question question_;
    std::uint64_t group_ = 0;
    /// Of the symbols the scan is done with, in whatever order: now, and before the file.
    std::uint64_t done_ = 0;
    std::uint64_t entered_ = 0;
    std::vector<FoundUse> found_; // in the file
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_SCAN_PROGRESS_HPP
