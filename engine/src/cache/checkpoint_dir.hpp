// What everyone who writes a cache directory's checkpoint parts shares: the writers' lock,
// the numbers its files are named by, and which files nobody names any more.
#ifndef ULSP_ENGINE_CACHE_CHECKPOINT_DIR_HPP
#define ULSP_ENGINE_CACHE_CHECKPOINT_DIR_HPP

#include "engine/cache/facts_store.hpp"
#include "engine/cache/pack_store.hpp"

#if defined(_WIN32)
#include "cache/checkpoint_lock_win.hpp"
#else
#include "engine/core/file_lock.hpp"
#endif

#include <cstdint>
#include <filesystem>
#include <utility>
#include <vector>

namespace ulsp::cache::detail {

#if defined(_WIN32)
using WriterLock = CheckpointLock;
#else
using WriterLock = core::FileLock;
#endif

/// Waits for whoever writes there now. An exclusive advisory lock on `dir/lock`, held for
/// one write: it ends with the value. Throws IoError.
WriterLock lock_writer(const std::filesystem::path& dir);

/// The number the next files are named by: past the index on disk, at least `requested`,
/// and of no file there. Under the writers' lock.
std::uint64_t next_sequence(const std::filesystem::path& dir, std::uint64_t requested);

/// The parts one write adds under its number. They go again with a write that fails: on a full
/// disk every try would leave some more. Under the writers' lock.
class NewParts {
public:
    NewParts(std::filesystem::path dir, std::uint64_t sequence)
        : dir_(std::move(dir)), sequence_(sequence) {}

    ~NewParts();
    NewParts(const NewParts&) = delete;
    NewParts& operator=(const NewParts&) = delete;
    NewParts(NewParts&&) = delete;
    NewParts& operator=(NewParts&&) = delete;

    /// An index names them.
    void keep() noexcept { kept_ = true; }

private:
    std::filesystem::path dir_;
    std::uint64_t sequence_;
    bool kept_ = false;
};

/// Removes what an index with these segments and packs does not name. Under the writers' lock.
void remove_stale(const std::filesystem::path& dir, const std::vector<FactsSegment>& segments,
                  const PackIndex& packs);

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_CACHE_CHECKPOINT_DIR_HPP
