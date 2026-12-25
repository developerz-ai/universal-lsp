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

FileLock::Handle FileLock::open(const fs::path& file) {
    const WinLocal owner_only = owner_only_descriptor(false);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), owner_only.get(), FALSE};
    Handle handle =
        own_handle(::CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 &attributes, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle) {
        throw lock_error(file, "open", static_cast<int>(::GetLastError()));
    }
    return handle;
}

std::optional<FileLock> FileLock::try_lock(const fs::path& file) {
    Handle handle = open(file);
    OVERLAPPED whole{};
    if (::LockFileEx(handle.get(), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD,
                     MAXDWORD, &whole) == 0) {
        const DWORD code = ::GetLastError();
        if (code == ERROR_LOCK_VIOLATION) {
            return std::nullopt;
        }
        throw lock_error(file, "lock", static_cast<int>(code));
    }
    return FileLock(std::move(handle));
}

FileLock FileLock::lock(const fs::path& file) {
    Handle handle = open(file);
    OVERLAPPED whole{};
    if (::LockFileEx(handle.get(), LOCKFILE_EXCLUSIVE_LOCK, 0, MAXDWORD, MAXDWORD, &whole) == 0) {
        throw lock_error(file, "lock", static_cast<int>(::GetLastError()));
    }
    return FileLock(std::move(handle));
}

#else

FileLock::Handle FileLock::open(const fs::path& file) {
    Handle fd(::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600));
    if (!fd.valid()) {
        throw lock_error(file, "open", errno);
    }
    return fd;
}

std::optional<FileLock> FileLock::try_lock(const fs::path& file) {
    Handle fd = open(file);
    while (::flock(fd.get(), LOCK_EX | LOCK_NB) != 0) {
        if (errno == EWOULDBLOCK) {
            return std::nullopt;
        }
        if (errno != EINTR) {
            throw lock_error(file, "lock", errno);
        }
    }
    return FileLock(std::move(fd));
}

FileLock FileLock::lock(const fs::path& file) {
    Handle fd = open(file);
    while (::flock(fd.get(), LOCK_EX) != 0) {
        if (errno != EINTR) {
            throw lock_error(file, "lock", errno);
        }
    }
    return FileLock(std::move(fd));
}

#endif

} // namespace ulsp::core
