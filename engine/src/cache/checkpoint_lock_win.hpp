#ifndef ULSP_ENGINE_CACHE_CHECKPOINT_LOCK_WIN_HPP
#define ULSP_ENGINE_CACHE_CHECKPOINT_LOCK_WIN_HPP

#if defined(_WIN32)
#include "engine/core/error.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <system_error>

namespace ulsp::cache::detail {

/// Serialize Windows checkpoint publication and protect snapshot copies from
/// a simultaneous rename of a part that Windows is trying to hard-link.
class CheckpointLock {
public:
    CheckpointLock(const std::filesystem::path& directory, bool exclusive) {
        const auto path = directory / "lock";
        handle_ = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            fail(path, ::GetLastError());
        }
        OVERLAPPED offset{};
        if (!::LockFileEx(handle_, exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0, 0, 1, 0, &offset)) {
            const DWORD error = ::GetLastError();
            ::CloseHandle(handle_);
            fail(path, error);
        }
    }

    ~CheckpointLock() { ::CloseHandle(handle_); }

    CheckpointLock(const CheckpointLock&) = delete;
    CheckpointLock& operator=(const CheckpointLock&) = delete;
    CheckpointLock(CheckpointLock&&) = delete;
    CheckpointLock& operator=(CheckpointLock&&) = delete;

private:
    [[noreturn]] static void fail(const std::filesystem::path& path, DWORD error) {
        throw core::IoError("cache::CheckpointLock",
                            path.string() + ": " +
                                std::system_category().message(static_cast<int>(error)),
                            "use a writable cache directory");
    }

    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

} // namespace ulsp::cache::detail

#endif // _WIN32
#endif // ULSP_ENGINE_CACHE_CHECKPOINT_LOCK_WIN_HPP
