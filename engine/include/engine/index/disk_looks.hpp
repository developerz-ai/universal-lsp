// Which files are on disk what was indexed, for all that one answer asks of them.
//
// A search for a name leaves a file closed when nothing indexed of it has the name and a stat
// shows that it is still that file (engine/src/index/known_words.hpp). One answer makes several
// such searches, `explore` one for who depends on the symbols, one for their tests and one for
// their uses, and each asked the disk of every file again. Within an answer the first look counts:
// it is as true of the moment the question came as any later one. No look outlives the answer, for
// that the watcher told of nothing since is no proof.
#ifndef ULSP_ENGINE_INDEX_DISK_LOOKS_HPP
#define ULSP_ENGINE_INDEX_DISK_LOOKS_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>

namespace ulsp::indexer {

class IndexSnapshot;

/// For the thread that has to answer alone: a scan's helpers judge the files it chose to open.
class DiskLooks {
public:
    DiskLooks() noexcept;
    ~DiskLooks();
    DiskLooks(DiskLooks&& other) noexcept;
    DiskLooks& operator=(DiskLooks&& other) noexcept;
    DiskLooks(const DiskLooks&) = delete;
    DiskLooks& operator=(const DiskLooks&) = delete;

    /// Whether `file` of `snap`, a workspace at `root`, is on disk what was indexed of it. False
    /// where no stat can tell: it was saved a moment before it was read, or cannot be looked at.
    /// Another version of the index than the last one's is looked at anew.
    bool as_indexed(const IndexSnapshot& snap, const std::filesystem::path& root,
                    std::uint32_t file);

    /// The stats it took.
    std::size_t taken() const noexcept;

private:
    struct State;
    std::unique_ptr<State> state_; // null: nothing was asked yet
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_DISK_LOOKS_HPP
