// An exclusive lock between processes, on a file: one daemon per user, one update at a
// time. The system lets it go when its holder ends, however it ends, so nothing is left
// to clean up and no lock is ever stale.
#ifndef ULSP_ENGINE_CORE_FILE_LOCK_HPP
#define ULSP_ENGINE_CORE_FILE_LOCK_HPP

#include "engine/core/handles.hpp"

#include <filesystem>
#include <optional>
#include <utility>

namespace ulsp::core {

/// Advisory, on a file it creates owner-only; released on destruction too. Throws IoError
/// when the file cannot be opened, or its filesystem has no locks.
class FileLock {
public:
    /// Nullopt when another holder has it.
    static std::optional<FileLock> try_lock(const std::filesystem::path& file);
    /// Waits for it.
    static FileLock lock(const std::filesystem::path& file);

private:
#if defined(_WIN32)
    using Handle = WinHandle;
#else
    using Handle = UniqueFd;
#endif

    explicit FileLock(Handle file) noexcept : file_(std::move(file)) {}

    static Handle open(const std::filesystem::path& file);

    Handle file_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_FILE_LOCK_HPP
