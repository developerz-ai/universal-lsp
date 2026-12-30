// What one file says of the names a scan looks for (engine/index/name_uses.hpp): where it writes
// each, and what every such place comes to for the symbols that have the name. No file has to know
// of another, so several are judged at once; name_uses.cpp puts together what they say in the order
// of the files, and what comes out is the same as if one had been read after the other.
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_JUDGE_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_JUDGE_HPP

#include "engine/index/name_uses.hpp"
#include "engine/index/scan_progress.hpp"
#include "index/asked_name.hpp"
#include "index/asked_words.hpp"
#include "index/name_verdict.hpp"
#include "index/scanned_files.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// NameScan::expired, looked at by whoever judges: once it has said so, that is how it stays.
class ScanTime {
public:
    explicit ScanTime(const NameScan& scan) : scan_(scan) {}

    bool over() {
        if (!over_ && scan_.expired && scan_.expired()) {
            over_ = true;
        }
        return over_;
    }

    bool was_over() const noexcept { return over_; }

private:
    const NameScan& scan_;
    std::atomic<bool> over_{false};
};

struct JudgedFile {
    std::uint32_t file = 0;
    /// What it adds, as its text goes: for a symbol whose limit this file reaches, up to there.
    std::vector<FoundUse> found;
    /// The symbols with a place in it that ParseBudget did not reach to.
    std::vector<std::size_t> left;
    /// The symbols whose name it writes, where it was not parsed when it was indexed: nothing says
    /// what a place in it means.
    std::vector<std::size_t> passed;
    /// The time ran out before its end, or before it was opened.
    bool late = false;
    /// Every place in it was judged, for each symbol the scan was not done with.
    bool whole = false;
    /// The hash of its text, where NameScan::progress wants it.
    core::Hash128 content{};
    /// What an earlier scan judged of that text (ResumedScan::enter says whether it still holds):
    /// then nothing else is here.
    std::optional<ScanProgress::Kept> kept;
};

/// The symbols of one pass, and what is known of each when a file is judged. Borrows all of it.
struct JudgedSymbols {
    std::span<const std::optional<NameSubject>> subjects;
    const std::vector<bool>& first; // of the definitions of one symbol
    /// What was found so far: a symbol with `more` is looked for no longer.
    std::span<const NameUses> uses;
};

class FileJudge {
public:
    FileJudge(const IndexSnapshot& snap, const NameScan& scan, const Pass& pass,
              const JudgedSymbols& symbols, const std::deque<AskedName>& asked,
              WorkspaceWords& workspace, ParseBudget& budget, ScanTime& time);

    /// From several threads at once, while nobody changes what this borrows.
    /// `anew`: whatever an earlier scan judged of it.
    JudgedFile judge(std::uint32_t file, const ResumedScan& resumed, bool anew = false) const;

    /// The symbols whose name `text` writes, ascending; nothing where a file's time ran out first.
    std::optional<std::vector<std::size_t>> writers(std::string_view text) const;

    /// How many of `uses` NameScan::limit counts.
    static std::size_t counted(const NameScan& scan, const NameUses& uses) {
        return uses.unexplained.size() + (scan.strings_count ? uses.quoted.size() : 0);
    }

private:
    class Reading;

    /// `file` has as many uses of `symbol` as are looked for: those after it need not look.
    void ends(std::size_t symbol, std::uint32_t file) const;

    bool ended_before(std::size_t symbol, std::uint32_t file) const {
        const auto first = ended_[symbol].load(std::memory_order_relaxed);
        return first != 0 && first <= file;
    }

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    const Pass& pass_;
    JudgedSymbols symbols_;
    const std::deque<AskedName>& asked_;
    AskedWords written_;
    WorkspaceWords& workspace_;
    ParseBudget& budget_;
    ScanTime& time_;
    /// By symbol: the first such file and one more, 0 for none. What is in the files before it is
    /// judged all the same, or the answer would go by which thread was faster.
    mutable std::vector<std::atomic<std::uint32_t>> ended_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_JUDGE_HPP
