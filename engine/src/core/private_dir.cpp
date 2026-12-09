#include "engine/core/private_dir.hpp"

#include "engine/core/error.hpp"

#include <random>
#include <string>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first: sddl.h needs its types.
#include <sddl.h>
#else
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#ifdef __linux__
#include <fcntl.h>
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
bool create_private(const fs::path& dir) {
#if defined(_WIN32)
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
#else
    return ::mkdir(dir.c_str(), S_IRWXU) == 0; // mkdir applies umask: 0700 & ~umask
#endif
}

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
    std::random_device seed;
    constexpr int attempts = 16;
    for (int i = 0; i < attempts; ++i) {
        fs::path candidate = parent / (std::string(prefix) + std::to_string(seed()));
        if (create_private(candidate)) {
            path_ = std::move(candidate);
            return;
        }
    }
    throw IoError("core::PrivateDir", "cannot create a private directory in " + parent.string(),
                  "check that the directory exists and is writable");
}

PrivateDir::~PrivateDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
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
