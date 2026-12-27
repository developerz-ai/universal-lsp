#include "engine/core/file_lock.hpp"

#include "engine/core/error.hpp"

#include <string>
#include <system_error>

#if defined(_WIN32)
#include "engine/core/private_dir.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>

#include <cerrno>
#endif

namespace ulsp::core {
namespace {

namespace fs = std::filesystem;

IoError lock_error(const fs::path& file, const char* what, int code) {
    return IoError("core::FileLock",
                   std::string("cannot ") + what + " '" + file.string() +
                       "': " + std::system_category().message(code),
                   "check that its directory is there, writable, and on a filesystem with locks");
}

} // namespace

#if defined(_WIN32)

void FileLock::unlock_and_close(void* handle) noexcept {
    OVERLAPPED whole{};
    ::UnlockFileEx(handle, 0, MAXDWORD, MAXDWORD, &whole);
    close_win_handle(handle);
}

bool FileLock::is_of(const fs::path& /*file*/) const noexcept {
    // Windows renames no directory with an open file in it: this one was deleted, or it is there.
    FILE_STANDARD_INFO info{};
    return ::GetFileInformationByHandleEx(file_.get(), FileStandardInfo, &info, sizeof(info)) ==
               0 ||
           (info.DeletePending == 0 && info.NumberOfLinks != 0);
}

std::optional<FileLock> FileLock::take(const fs::path& file, bool wait) {
    const WinLocal owner_only = owner_only_descriptor(false);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), owner_only.get(), FALSE};
    const DWORD how = LOCKFILE_EXCLUSIVE_LOCK | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY);
    for (;;) {
        WinHandle handle =
            own_handle(::CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     &attributes, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!handle) {
            throw lock_error(file, "open", static_cast<int>(::GetLastError()));
        }
        OVERLAPPED whole{};
        if (::LockFileEx(handle.get(), how, 0, MAXDWORD, MAXDWORD, &whole) == 0) {
            const DWORD code = ::GetLastError();
            if (code == ERROR_LOCK_VIOLATION && !wait) {
                return std::nullopt;
            }
            throw lock_error(file, "lock", static_cast<int>(code));
        }
        FileLock mine{Handle(handle.release())};
        if (mine.is_of(file)) {
            return mine;
        }
    }
}

#else

bool FileLock::is_of(const fs::path& file) const noexcept {
    struct stat held {};

    struct stat there {};

    if (::fstat(file_.get(), &held) != 0 || ::stat(file.c_str(), &there) != 0) {
        return errno != ENOENT && errno != ENOTDIR;
    }
    return held.st_ino == there.st_ino && held.st_dev == there.st_dev;
}

std::optional<FileLock> FileLock::take(const fs::path& file, bool wait) {
    const int how = LOCK_EX | (wait ? 0 : LOCK_NB);
    for (;;) {
        FileLock mine(Handle(::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600)));
        if (!mine.file_.valid()) {
            throw lock_error(file, "open", errno);
        }
        while (::flock(mine.file_.get(), how) != 0) {
            if (errno == EWOULDBLOCK) {
                return std::nullopt;
            }
            if (errno != EINTR) {
                throw lock_error(file, "lock", errno);
            }
        }
        if (mine.is_of(file)) {
            return mine;
        }
    }
}

#endif

std::optional<FileLock> FileLock::try_lock(const fs::path& file) {
    return take(file, false);
}

FileLock FileLock::lock(const fs::path& file) {
    for (;;) {
        if (std::optional<FileLock> mine = take(file, true)) {
            return *std::move(mine);
        }
    }
}

} // namespace ulsp::core
