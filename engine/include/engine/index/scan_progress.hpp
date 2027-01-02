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
#include <functional>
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

/// Thread-safe. Keeps the files of every question about an index, for one answer may ask several: a
/// rename that takes another definition in asks anew, of both. With the last one alone each call
/// would begin the first again.
class ScanProgress {
public:
    /// How many bytes are kept. Past that those go whose question was asked longest ago, and never
    /// those of the one that is judged. A name that stands in most files of a repository as large
    /// as vscode comes to some 8 MB for each question, and a rename of it asks up to five.
    static constexpr std::size_t most = std::size_t{64} << 20U;
    /// How many questions: one that had no time for a single file is remembered as well.
    static constexpr std::size_t most_questions = 64;

    explicit ScanProgress(std::size_t bytes = most) : most_(bytes) {}

    struct Question {
        std::filesystem::path root;
        std::uint64_t epoch = 0;
        core::Hash128 nodes; // of the symbols asked about, in their order
        std::size_t limit = 0;
        bool again = false;
        bool as_one = false;
        bool imports_told = false;
        bool modules_told = false;
        bool strings_count = false;

        friend bool operator==(const Question&, const Question&) = default;
    };

    /// One reading of a file: a page is read for the names of a script, and again for a sheet's.
    struct Reading {
        std::uint32_t file = 0;
        std::uint64_t group = 0; // of languages that share names

        friend auto operator<=>(const Reading&, const Reading&) = default;
    };

    /// What one reading added to the answer.
    struct Judged {
        std::vector<FoundUse> found;
        /// The symbols that reached the limit in it: what is after that was not judged for them.
        std::vector<std::size_t> ended;
    };

    struct Kept {
        core::Hash128 text; // that was judged
        /// The symbols the scan was done with before it: no place was judged for those.
        std::uint64_t done = 0;
        Judged judged;
    };

    /// What follows is about `question`. Those about the same root at an earlier epoch are dropped:
    /// no answer is given from that index any more. Where a later one was asked already nothing is
    /// kept for this one, whose index that is.
    void ask(const Question& question);

    /// What `kept` is counted as, with its place in the list.
    static std::size_t bytes_of(const Kept& kept);

    /// What is kept of `reading`, when `text`, the hash of what the file holds, is what was judged.
    std::optional<Kept> of(const Question& question, const Reading& reading,
                           const core::Hash128& text) const;
    void add(const Question& question, const Reading& reading, Kept judged);

    /// How many readings are kept, of all questions.
    std::size_t files() const;

private:
    struct Asked {
        Question question;
        std::map<Reading, Kept> files;
        std::size_t bytes = 0;
    };

    /// The one that is `question`, or the end. Under the lock.
    std::vector<Asked>::iterator find(const Question& question);

    mutable std::mutex mutex_;
    std::size_t most_;
    std::size_t kept_ = 0;     // bytes
    std::vector<Asked> asked_; // the one asked last is the last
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

    /// Whether `use` is one of those NameScan::limit is for.
    bool counts(const FoundUse& use) const;

    /// Whether anything is kept of what is judged.
    bool goes_on() const noexcept { return progress_ != nullptr; }

    /// What an earlier scan judged of `file`, which holds the text with the hash `text`: enter()
    /// says whether that is the answer here. From any thread.
    std::optional<ScanProgress::Kept> kept(std::uint32_t file, const core::Hash128& text) const {
        return goes_on() ? progress_->of(question_, {file, group_}, text) : std::nullopt;
    }

    /// The next file, in their order: what it adds as `kept` says, or nothing when it has to be
    /// judged, which this begins. `so_far`: how many places that count a symbol has from the
    /// files before it.
    std::optional<std::vector<FoundUse>>
    enter(std::optional<ScanProgress::Kept> kept,
          const std::function<std::size_t(std::size_t symbol)>& so_far);

    /// The file entered last adds `use`.
    void found(const FoundUse& use);

    /// Nothing more is looked for of `symbol`, which reached the limit.
    void done_with(std::size_t symbol);

    /// The file entered last, `file` with a text of that hash, was judged to its end.
    void leave(std::uint32_t file, const core::Hash128& text);

private:
    ScanProgress* progress_;
    ScanProgress::Question question_;
    std::uint64_t group_ = 0;
    /// Of the symbols the scan is done with, in whatever order: now, and before the file.
    std::uint64_t done_ = 0;
    std::uint64_t entered_ = 0;
    ScanProgress::Judged judged_; // in the file
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_SCAN_PROGRESS_HPP
