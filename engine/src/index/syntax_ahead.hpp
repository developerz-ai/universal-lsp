// Reads what the syntax says of the next files on several threads, for a scan that has to judge
// them one after the other: NameScan::most_parsed goes to the files in their order, and so does
// what one of them teaches the rest of an answer (ReadPlaces). Nothing is judged here. The scan
// goes its way as it would alone, and takes from a file's store what it would have parsed the file
// for; what lies beyond its end goes with the stores nobody asked. So no answer tells how many
// threads there were, or which was faster.
//
// Most scans parse nothing, and one asked again never does: nothing is read ahead, and no thread
// started, before the scan has had to parse a file itself.
#ifndef ULSP_ENGINE_SRC_INDEX_SYNTAX_AHEAD_HPP
#define ULSP_ENGINE_SRC_INDEX_SYNTAX_AHEAD_HPP

#include "engine/core/helpers.hpp"
#include "index/file_judge.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace ulsp::indexer {

class SyntaxAhead {
public:
    struct Next {
        std::uint32_t file = 0;
        std::size_t bytes = 0;
    };

    /// `next(at)`: the file at `at` of a scan's [0, end), nothing for one that it does not open.
    SyntaxAhead(const FileJudge& judge, core::Helpers& readers, std::uint32_t end,
                std::function<std::optional<Next>(std::uint32_t at)> next)
        : judge_(judge), readers_(readers), end_(end), next_(std::move(next)),
          window_(readers.threads()) {}

    /// What was read of `file`, at `at`, which is judged next; null: nothing. It is there until the
    /// next call. `left`: the bytes that may still be parsed, no more than which are read ahead.
    ReadAhead* before(std::uint32_t at, std::uint32_t file, std::size_t left);

private:
    void read(std::uint32_t at, std::size_t left);

    const FileJudge& judge_;
    core::Helpers& readers_;
    std::uint32_t end_;
    std::function<std::optional<Next>(std::uint32_t)> next_;
    std::size_t window_;       // so many files at once
    std::uint32_t looked_ = 0; // every place before it was read ahead, or is not
    std::map<std::uint32_t, std::unique_ptr<ReadAhead>> read_; // by file
    std::unique_ptr<ReadAhead> current_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SYNTAX_AHEAD_HPP
