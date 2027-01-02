// An exclusive lock between processes, on a file: one daemon per user, one update at a
// time. The system lets it go when its holder ends, however it ends, so nothing is left
// to clean up and no lock is ever stale. Unless somebody deletes the file: the next one
// locks another of that name, and neither keeps the other out (`is_of`).
#ifndef ULSP_ENGINE_CORE_FILE_LOCK_HPP
#define ULSP_ENGINE_CORE_FILE_LOCK_HPP

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <filesystem>
#include <optional>
#include <utility>

namespace ulsp::core {

/// The file is there, nobody is known to have it, and the system locks it for nobody: its
/// filesystem has no locks, or the server that keeps them does not answer.
class LockRefused final : public IoError {
public:
    using IoError::IoError;
};

/// Advisory, on a file it creates owner-only; released on destruction too. Throws IoError
/// when the file cannot be opened, LockRefused when its filesystem has no locks.
class FileLock {
public:
    /// Nullopt when another holder has it.
    static std::optional<FileLock> try_lock(const std::filesystem::path& file);
    /// Waits for it.
    static FileLock lock(const std::filesystem::path& file);

    /// Whether what it holds is still the file of that name, the one everybody else asks for.
    /// A lock is given out only as it is.
    bool is_of(const std::filesystem::path& file) const noexcept;

private:
#if defined(_WIN32)
    /// Before the handle closes: Windows unlocks only eventually after that.
    static void unlock_and_close(void* handle) noexcept;
    using Handle = core::Handle<void, unlock_and_close>;
#else
    using Handle = UniqueFd;
#endif

    explicit FileLock(Handle file) noexcept : file_(std::move(file)) {}

    /// Nullopt when another holder has it, and `wait` is false.
    static std::optional<FileLock> take(const std::filesystem::path& file, bool wait);

    Handle file_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_FILE_LOCK_HPP
