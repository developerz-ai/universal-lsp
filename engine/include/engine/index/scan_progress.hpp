// How far the scan for one symbol came (engine/index/name_uses.hpp), for the same question
// asked again. A name that is a common word stands in thousands of files, and to parse them
// takes longer than an answer may: without this, each call reads the same first files.
#ifndef ULSP_ENGINE_INDEX_SCAN_PROGRESS_HPP
#define ULSP_ENGINE_INDEX_SCAN_PROGRESS_HPP

#include "engine/core/hash.hpp"
#include "engine/index/name_uses.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Thread-safe. Keeps the files of the question asked last.
class ScanProgress {
public:
    struct Question {
        std::filesystem::path root;
        std::uint64_t epoch = 0;
        std::vector<std::uint32_t> nodes;
        std::size_t limit = 0;
        bool again = false;
        bool imports_told = false;

        friend bool operator==(const Question&, const Question&) = default;
    };

    /// What a file added to the answers, by the index of the node: of most it is nothing.
    using Added = std::vector<std::pair<std::size_t, NameUses>>;

    /// What `file` added to them, when it still holds what was judged.
    std::optional<Added> of(const Question& question, std::uint32_t file,
                            std::string_view text) const;
    void add(const Question& question, std::uint32_t file, std::string_view text, Added found);

    /// The files judged for the question asked last.
    std::size_t files() const;

private:
    struct Judged {
        core::Hash128 text;
        Added found;
    };

    mutable std::mutex mutex_;
    Question last_;
    std::map<std::uint32_t, Judged> files_;
};

/// The part of a scan for one symbol that goes on where the last one stopped. Does nothing
/// for a scan that has no `NameScan::progress`, asks for several, or leaves files or places out:
/// what it did not judge would be missing from the answer to who wants all of it.
class ResumedScan {
public:
    ResumedScan(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                const NameScan& scan);

    /// Adds what is known of `file` to `out`, an answer a node; false when nothing is.
    bool knows(std::uint32_t file, std::string_view text, std::vector<NameUses>& out) const;

    /// Before a file is judged: `out` has what those before it added.
    void enter(const std::vector<NameUses>& out);

    /// `file` was judged to its end, for each node.
    void leave(std::uint32_t file, std::string_view text, const std::vector<NameUses>& out) const;

private:
    ScanProgress* progress_;
    ScanProgress::Question question_;
    std::vector<std::array<std::size_t, 5>> had_; // by node, of each list a file adds to
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_SCAN_PROGRESS_HPP
