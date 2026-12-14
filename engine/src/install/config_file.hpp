// Reading a client config. The path is opened once, without following a link;
// the type check, the bytes and the file's identity all come from that handle,
// so a name swapped meanwhile changes none of them. Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_CONFIG_FILE_HPP
#define ULSP_ENGINE_SRC_INSTALL_CONFIG_FILE_HPP

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace ulsp::install {

struct ConfigFile {
    std::string bytes;
    /// Names this file and no other: a rename keeps it, a new file of the same
    /// name and bytes has another. An inode number is reused, so it comes with
    /// the creation time where the system has one. The device is left out: its
    /// number may change when the machine restarts.
    std::string identity;
};

namespace detail {

inline core::IoError unreadable(const std::filesystem::path& path, const std::string& problem) {
    return core::IoError("install", path.string() + ": " + problem,
                         "check the file's permissions; nothing else was changed");
}

inline core::IoError linked(const std::filesystem::path& path) {
    return unreadable(path, "is a symbolic link; install edits regular files only "
                            "(edit the file it points at by hand)");
}

inline std::string exists_unread(int error) {
    return "exists but cannot be read (" + std::system_category().message(error) + ")";
}

#if !defined(_WIN32)
inline std::string file_identity([[maybe_unused]] int fd, const struct stat& info) {
    std::string identity = std::to_string(info.st_ino);
#if defined(__linux__) && defined(STATX_BTIME)
    struct statx born {};

    if (::statx(fd, "", AT_EMPTY_PATH, STATX_BTIME, &born) == 0 &&
        (born.stx_mask & STATX_BTIME) != 0) {
        identity += ":" + std::to_string(born.stx_btime.tv_sec) + "." +
                    std::to_string(born.stx_btime.tv_nsec);
    }
#elif defined(__APPLE__)
    identity += ":" + std::to_string(info.st_birthtimespec.tv_sec) + "." +
                std::to_string(info.st_birthtimespec.tv_nsec);
#endif
    return identity;
}
#endif

#if defined(_WIN32)
/// No creation time: NTFS may give a renamed file the one its new name had
/// before, and its file index already carries a reuse count.
inline std::string file_identity(const BY_HANDLE_FILE_INFORMATION& info) {
    return std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(info.nFileIndexHigh) +
           ":" + std::to_string(info.nFileIndexLow);
}
#endif

} // namespace detail

/// Whether the recorded identity proves that the file now there is the one
/// recorded. A bare inode number never does: a later file may have been given it.
inline bool same_file(std::string_view recorded, std::string_view now) {
    return recorded.find(':') != std::string_view::npos && recorded == now;
}

/// The identity of a directory, as `ConfigFile::identity`. Empty when there is
/// none of that name, or a link.
inline std::string directory_identity(const std::filesystem::path& path) {
#if defined(_WIN32)
    const core::WinHandle handle = core::own_handle(::CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    const bool found = handle && ::GetFileInformationByHandle(handle.get(), &info) != 0 &&
                       (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                       (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
    return found ? detail::file_identity(info) : std::string();
#else
    const core::UniqueFd fd(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    struct stat info {};

    return fd.valid() && ::fstat(fd.get(), &info) == 0 ? detail::file_identity(fd.get(), info)
                                                       : std::string();
#endif
}

/// Removes `path` only while it is an empty directory: never a file that took its
/// name. Another empty directory put there meanwhile holds nothing to lose.
inline void remove_empty_directory(const std::filesystem::path& path) noexcept {
#if defined(_WIN32)
    static_cast<void>(::RemoveDirectoryW(path.c_str()));
#else
    static_cast<void>(::rmdir(path.c_str()));
#endif
}

/// nullopt only when `path` does not exist. One that exists but is a link, is
/// not a regular file or cannot be read fails: treating it as absent would
/// overwrite it unsaved. `opened` runs between opening and reading (tests).
inline core::Result<std::optional<ConfigFile>>
read_config(const std::filesystem::path& path, const std::function<void()>& opened = {}) {
    ConfigFile file;
    std::array<char, 16384> chunk{};
#if defined(_WIN32)
    const core::WinHandle handle = core::own_handle(::CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!handle) {
        const DWORD error = ::GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return std::optional<ConfigFile>{};
        }
        return core::fail(detail::unreadable(path, detail::exists_unread(static_cast<int>(error))));
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandle(handle.get(), &info) == 0) {
        return core::fail(
            detail::unreadable(path, detail::exists_unread(static_cast<int>(::GetLastError()))));
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return core::fail(detail::linked(path));
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
        ::GetFileType(handle.get()) != FILE_TYPE_DISK) {
        return core::fail(
            detail::unreadable(path, "exists but cannot be read (not a regular file)"));
    }
    file.identity = detail::file_identity(info);
    if (opened) {
        opened();
    }
    for (;;) {
        DWORD count = 0;
        if (::ReadFile(handle.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &count,
                       nullptr) == 0) {
            return core::fail(detail::unreadable(
                path, detail::exists_unread(static_cast<int>(::GetLastError()))));
        }
        if (count == 0) {
            return std::optional<ConfigFile>(std::move(file));
        }
        file.bytes.append(chunk.data(), count);
    }
#else
    // O_NONBLOCK: a FIFO of that name must not hang the open.
    const core::UniqueFd fd(::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (!fd.valid()) {
        if (errno == ENOENT) {
            return std::optional<ConfigFile>{};
        }
        return core::fail(errno == ELOOP ? detail::linked(path)
                                         : detail::unreadable(path, detail::exists_unread(errno)));
    }

    struct stat info {};

    if (::fstat(fd.get(), &info) != 0) {
        return core::fail(detail::unreadable(path, detail::exists_unread(errno)));
    }
    if (!S_ISREG(info.st_mode)) {
        return core::fail(
            detail::unreadable(path, "exists but cannot be read (not a regular file)"));
    }
    file.identity = detail::file_identity(fd.get(), info);
    if (opened) {
        opened();
    }
    for (;;) {
        const ssize_t count = ::read(fd.get(), chunk.data(), chunk.size());
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            return core::fail(detail::unreadable(path, detail::exists_unread(errno)));
        }
        if (count == 0) {
            return std::optional<ConfigFile>(std::move(file));
        }
        file.bytes.append(chunk.data(), static_cast<std::size_t>(count));
    }
#endif
}

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_CONFIG_FILE_HPP
