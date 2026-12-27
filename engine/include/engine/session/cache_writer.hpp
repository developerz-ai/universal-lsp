// Cross-process sharing of one engine cache directory (ADR 0015).
//
// CacheWriterLock — exactly one writer per cache directory, elected by an
//   exclusive non-blocking lock on `<cache>/writer.lock` held for as long as
//   the process writes. The kernel drops it when the holder exits, however it
//   exits, so a reader's next `try_acquire` takes over. Two processes never
//   both write; atomic checkpoint replacement means a reader never reads a
//   torn one.
// CheckpointWatch — a reader's way to notice the writer published a new
//   checkpoint: inotify on the cache directory where the platform has it, a
//   stat of `index.ulix` (inode, size, mtime) otherwise. Either way the
//   verdict is the file's identity, so both paths answer the same.
#ifndef ULSP_ENGINE_SESSION_CACHE_WRITER_HPP
#define ULSP_ENGINE_SESSION_CACHE_WRITER_HPP

#include "engine/core/file_lock.hpp"
#include "engine/core/handles.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>

namespace ulsp::session {

inline constexpr const char* writer_lock_file = "writer.lock";

class CacheWriterLock {
public:
    /// Of `cache_dir`; takes nothing yet.
    explicit CacheWriterLock(const std::filesystem::path& cache_dir);

    /// Takes the lock if no other holder has it, anew when it was `lost`; true while held. Never
    /// blocks. Throws IoError when nobody can have it there: the file cannot be opened, the
    /// filesystem has no locks. A lost one stays lost then.
    bool try_acquire();

    /// Or `lost`: nobody else is known to have it.
    bool held() const noexcept { return lock_ || lost_; }

    /// Held, and the directory was deleted since: another process takes a lock of its own there.
    bool lost() const noexcept { return lost_ || (lock_ && !lock_->is_of(file_)); }

    void release() noexcept {
        lock_.reset();
        lost_ = false;
    }

private:
    std::filesystem::path file_;
    std::optional<core::FileLock> lock_;
    bool lost_ = false;
};

/// What identifies one published checkpoint file.
struct FileIdentity {
    std::uint64_t inode = 0;
    std::uint64_t size = 0;
    std::int64_t mtime_ns = 0;

    friend bool operator==(const FileIdentity&, const FileIdentity&) = default;
};

/// The identity of `file`; nullopt when it does not exist.
std::optional<FileIdentity> identify(const std::filesystem::path& file);

class CheckpointWatch {
public:
    /// Watches `cache_dir/index.ulix`; the identity now is the baseline.
    explicit CheckpointWatch(const std::filesystem::path& cache_dir);
    ~CheckpointWatch() = default;
    CheckpointWatch(const CheckpointWatch&) = delete;
    CheckpointWatch& operator=(const CheckpointWatch&) = delete;
    CheckpointWatch(CheckpointWatch&&) = delete;
    CheckpointWatch& operator=(CheckpointWatch&&) = delete;

    /// True when the checkpoint's identity differs from the baseline; the
    /// baseline then moves to it. Never blocks.
    bool changed();

    /// Whether inotify backs this watch (else every call stats).
    bool notified() const noexcept {
#if defined(_WIN32)
        return false;
#else
        return inotify_.valid();
#endif
    }

private:
#if defined(__linux__)
    /// The directory as it is there now; without a watch when it is not.
    void watch_directory();
#endif

    std::filesystem::path file_;
    std::optional<FileIdentity> seen_;
#if !defined(_WIN32)
    core::UniqueFd inotify_;
#endif
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_CACHE_WRITER_HPP
