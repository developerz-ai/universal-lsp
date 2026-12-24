// Near-copies of a file: `scheduler/multi_thread/queue.rs` and
// `scheduler/multi_thread_alt/queue.rs`. An answer that shows both says everything twice.
#ifndef ULSP_ENGINE_INDEX_TWIN_FILES_HPP
#define ULSP_ENGINE_INDEX_TWIN_FILES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// A file left out of an answer for another that is nearly the same.
struct TwinFile {
    std::uint32_t file = 0; // index into IndexSnapshot::files()
    std::uint32_t of = 0;   // the one shown
};

/// The files of an answer, asked for in the order of how good they are: the first of
/// several twins stays.
class TwinFiles {
public:
    explicit TwinFiles(const IndexSnapshot& snap) : snap_(snap) {}

    /// Whether `file` is a twin of one asked for before: called the same, in another
    /// directory, and with nearly the same definitions.
    bool leaves_out(std::uint32_t file);

    const std::vector<TwinFile>& left_out() const noexcept { return left_out_; }

private:
    /// A file asked for, with the qualified names it defines once they were compared.
    struct Asked {
        std::uint32_t file = 0;
        std::optional<std::vector<std::string_view>> names; // sorted, each once
    };

    const std::vector<std::string_view>& names(Asked& asked) const;

    const IndexSnapshot& snap_;
    std::vector<Asked> kept_;
    std::vector<TwinFile> left_out_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_TWIN_FILES_HPP
