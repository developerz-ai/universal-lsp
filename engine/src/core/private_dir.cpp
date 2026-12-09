#include "engine/core/private_dir.hpp"

#include "engine/core/error.hpp"

#include <array>
#include <cstddef>
#include <random>
#include <string>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first: the security headers need its types.
#include <aclapi.h>
#include <sddl.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <sys/acl.h>

#include <cstdio>
#endif
#endif

namespace ulsp::core {

namespace fs = std::filesystem;

namespace {

/// Creates `dir` owner-only from the first instant: no window in which a
/// permissive umask (POSIX) or an inherited ACL (Windows) leaves it open.
/// false when the name exists.
#if defined(_WIN32)
bool create_private(const fs::path& dir) {
    // A protected DACL (no inheritance from the parent) granting the owner
    // alone full access, to this directory and everything created in it.
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;OW)", SDDL_REVISION_1, &descriptor, nullptr) == 0) {
        throw IoError("core::PrivateDir", "cannot build an owner-only security descriptor",
                      "report it: the descriptor is a constant");
    }
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const BOOL created = CreateDirectoryW(dir.c_str(), &attributes);
    LocalFree(descriptor);
    return created != 0;
}

bool owned_directory(HANDLE directory) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(directory, &info) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return false;
    }
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return false;
    }
    alignas(TOKEN_OWNER) std::array<std::byte, sizeof(TOKEN_OWNER) + SECURITY_MAX_SID_SIZE> data{};
    DWORD bytes = 0;
    const BOOL read = GetTokenInformation(token, TokenOwner, data.data(),
                                          static_cast<DWORD>(data.size()), &bytes);
    CloseHandle(token);
    if (read == 0) {
        return false;
    }
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(directory, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr,
                        nullptr, nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    const bool owned = EqualSid(owner, reinterpret_cast<const TOKEN_OWNER*>(data.data())->Owner);
    LocalFree(descriptor);
    return owned;
}

bool same_directory(HANDLE directory, const fs::path& path) {
    const HANDLE named = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (named == INVALID_HANDLE_VALUE) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION held_info{};
    BY_HANDLE_FILE_INFORMATION named_info{};
    const bool same = GetFileInformationByHandle(directory, &held_info) != 0 &&
                      GetFileInformationByHandle(named, &named_info) != 0 &&
                      held_info.dwVolumeSerialNumber == named_info.dwVolumeSerialNumber &&
                      held_info.nFileIndexHigh == named_info.nFileIndexHigh &&
                      held_info.nFileIndexLow == named_info.nFileIndexLow;
    CloseHandle(named);
    return same;
}
#else
/// A trusted ancestor cannot be replaced by another UID. Sticky shared
/// directories like /tmp are safe when owned by root or this process's UID.
void require_stable_parent(const fs::path& path) {
    fs::path component;
    for (const auto& part : path) {
        component /= part;

        struct stat info {};

        if (::lstat(component.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
            (info.st_uid != 0 && info.st_uid != ::geteuid()) ||
            ((info.st_mode & (S_IWGRP | S_IWOTH)) != 0 && (info.st_mode & S_ISVTX) == 0)) {
            throw IoError("core::PrivateDir", "unsafe staging parent " + component.string(),
                          "choose a directory under an owner-controlled or sticky directory");
        }
        if (info.st_uid == ::geteuid() && (info.st_mode & (S_IXGRP | S_IXOTH)) == 0) {
            return; // no other unprivileged UID can traverse the remaining path
        }
    }
}

/// Remove contents by descriptor, never by following links or reopening the
/// staging directory's name. fdopendir takes ownership of its descriptor.
void clear_dir(int fd) noexcept {
    const int scan = ::openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (scan < 0) {
        return;
    }
    DIR* dir = ::fdopendir(scan);
    if (dir == nullptr) {
        ::close(scan);
        return;
    }
    const Handle<DIR, ::closedir> owned(dir);
    while (const auto* entry = ::readdir(dir)) {
        const std::string_view name(entry->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        const UniqueFd child(
            ::openat(fd, entry->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (child.valid()) {
            clear_dir(child.get());
            ::unlinkat(fd, entry->d_name, AT_REMOVEDIR);
        } else {
            ::unlinkat(fd, entry->d_name, 0);
        }
    }
}
#endif

#if defined(__linux__) || defined(__APPLE__)
void require_plain_access(const fs::path& path) {
#if defined(__linux__)
    const bool has_acl = ::lgetxattr(path.c_str(), "system.posix_acl_access", nullptr, 0) >= 0;
    const bool missing = !has_acl && (errno == ENODATA || errno == ENOTSUP);
#else
    acl_t acl = ::acl_get_link_np(path.c_str(), ACL_TYPE_EXTENDED);
    const bool has_acl = acl != nullptr;
    const bool missing = !has_acl && (errno == ENOENT || errno == ENOTSUP);
    if (has_acl) {
        ::acl_free(acl);
    }
#endif
    // POSIX group bits can be the ACL mask, so copying just the mode can
    // grant access to the owning group that did not have it before.
    if (!missing) {
        throw IoError("core::replace_file",
                      path.string() + (has_acl ? " has an access control list"
                                               : ": cannot check its access control list"),
                      "edit it by hand to preserve its access rules");
    }
}
#endif

/// Gives `staged` what `dest` grants: its mode and, on POSIX, its owner and
/// group — a new inode would otherwise hand group access to another group.
void take_access(const fs::path& staged, const fs::path& dest, const fs::file_status& status) {
    std::error_code ec;
#if !defined(_WIN32)
#if defined(__linux__) || defined(__APPLE__)
    require_plain_access(dest);
    require_plain_access(staged);
#endif
    struct stat was {};

    struct stat now {};

    if (::stat(dest.c_str(), &was) != 0 || ::stat(staged.c_str(), &now) != 0 ||
        ((was.st_uid != now.st_uid || was.st_gid != now.st_gid) &&
         ::chown(staged.c_str(), was.st_uid, was.st_gid) != 0)) {
        throw IoError("core::replace_file", dest.string() + ": cannot preserve its owner and group",
                      "edit it by hand, or run as its owner");
    }
#endif
    fs::permissions(staged, status.permissions(), ec);
    if (ec) {
        throw IoError("core::replace_file",
                      "cannot give " + staged.string() + " the mode of " + dest.string(),
                      "check the directory is writable");
    }
}

} // namespace

PrivateDir::PrivateDir(const fs::path& parent, std::string_view prefix) {
    std::error_code ec;
    const auto base = fs::canonical(parent, ec);
    if (ec) {
        throw IoError("core::PrivateDir", "cannot inspect staging parent " + parent.string(),
                      "check that the directory exists and is accessible");
    }
#if !defined(_WIN32)
    require_stable_parent(base);
    parent_ = UniqueFd(::open(base.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!parent_.valid()) {
        throw IoError("core::PrivateDir", "cannot open staging parent " + base.string(),
                      "choose an accessible directory");
    }
#endif
    std::random_device seed;
    constexpr int attempts = 16;
    for (int i = 0; i < attempts; ++i) {
        const auto name = std::string(prefix) + std::to_string(seed());
        fs::path candidate = base / name;
#if defined(_WIN32)
        if (!create_private(candidate)) {
            continue;
        }
        // Hold the directory open without FILE_SHARE_DELETE so its name
        // stays put until it can be removed through this handle.
        directory_ =
            CreateFileW(candidate.c_str(), DELETE | FILE_READ_ATTRIBUTES | READ_CONTROL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (directory_ == INVALID_HANDLE_VALUE || !owned_directory(directory_)) {
            if (directory_ != INVALID_HANDLE_VALUE) {
                CloseHandle(directory_);
            }
            directory_ = nullptr;
            break;
        }
#else
        if (::mkdirat(parent_.get(), name.c_str(), S_IRWXU) != 0) {
            continue;
        }
        directory_ = UniqueFd(
            ::openat(parent_.get(), name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (!directory_.valid()) {
            ::unlinkat(parent_.get(), name.c_str(), AT_REMOVEDIR);
            break;
        }
#endif
        path_ = std::move(candidate);
        return;
    }
    throw IoError("core::PrivateDir", "cannot create a private directory in " + parent.string(),
                  "check that the directory exists and is writable");
}

PrivateDir::~PrivateDir() {
#if defined(_WIN32)
    // The open handle locks the root name. Remove its children first, then
    // mark the directory itself for deletion and close the handle.
    if (same_directory(directory_, path_)) {
        std::error_code ec;
        fs::directory_iterator entries(path_, ec);
        while (entries != fs::directory_iterator{}) {
            fs::remove_all(entries->path(), ec);
            entries.increment(ec);
        }
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(directory_, FileDispositionInfo, &disposition,
                                   sizeof(disposition));
    }
    CloseHandle(directory_);
#else
    struct stat held {};

    struct stat named {};

    const auto name = path_.filename();
    if (::fstat(directory_.get(), &held) == 0 &&
        ::fstatat(parent_.get(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW) == 0 &&
        held.st_dev == named.st_dev && held.st_ino == named.st_ino) {
        clear_dir(directory_.get());
        ::unlinkat(parent_.get(), name.c_str(), AT_REMOVEDIR);
    }
#endif
}

void replace_file(const fs::path& staged, const fs::path& dest) {
    std::error_code ec;
    const fs::file_status link = fs::symlink_status(dest, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        throw IoError("core::replace_file",
                      dest.string() + ": cannot inspect it (" + ec.message() + ")",
                      "check the directory is accessible");
    }
    if (fs::is_symlink(link)) {
        throw IoError("core::replace_file", dest.string() + " is a symbolic link",
                      "write to the file it points at, or remove the link");
    }
    if (fs::exists(link)) {
        take_access(staged, dest, link); // a 0600 file never becomes 0644
    }
    fs::rename(staged, dest, ec);
    if (ec) {
        throw IoError("core::replace_file", dest.string() + ": cannot replace it",
                      "check the directory is writable");
    }
}

void publish_new(const fs::path& staged, const fs::path& dest) {
    std::error_code ec;
#if defined(_WIN32)
    if (MoveFileExW(staged.c_str(), dest.c_str(), 0) != 0) {
        return;
    }
    ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
#if defined(__linux__)
    if (::syscall(SYS_renameat2, AT_FDCWD, staged.c_str(), AT_FDCWD, dest.c_str(),
                  RENAME_NOREPLACE) == 0) {
        return;
    }
#elif defined(__APPLE__)
    if (::renamex_np(staged.c_str(), dest.c_str(), RENAME_EXCL) == 0) {
        return;
    }
#endif
#if defined(__linux__) || defined(__APPLE__)
    if (errno != ENOSYS && errno != EINVAL && errno != ENOTSUP) {
        ec = std::error_code(errno, std::generic_category());
    } else
#endif
    {
        // Older kernels/filesystems may still support an atomic hard link.
        fs::create_hard_link(staged, dest, ec);
    }
#endif
    if (ec == std::errc::file_exists) {
        throw IoError("core::publish_new", dest.string() + " already exists",
                      "remove it first, or choose a new path");
    }
    if (ec) {
        throw IoError("core::publish_new",
                      dest.string() + ": cannot create it (" + ec.message() + ")",
                      "use a writable directory on a filesystem that supports no-clobber "
                      "rename or hard links");
    }
}

} // namespace ulsp::core
