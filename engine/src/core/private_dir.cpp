#include "engine/core/private_dir.hpp"

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/path_encoding.hpp"

#include <array>
#include <cstddef>
#include <random>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first: the security headers need its types.
#include "private_dir_security_win.hpp"

#include <aclapi.h>
#include <sddl.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#ifdef __linux__
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <sys/acl.h>

#endif
#endif

namespace ulsp::core {

namespace fs = std::filesystem;

namespace {

#if defined(_WIN32)
using UserSid = std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE>;

bool read_user_sid(UserSid& data) {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return false;
    }
    DWORD bytes = 0;
    const BOOL read =
        GetTokenInformation(token, TokenUser, data.data(), static_cast<DWORD>(data.size()), &bytes);
    CloseHandle(token);
    return read != 0;
}

HANDLE open_parent(const fs::path& path) {
    const HANDLE parent =
        ::CreateFileW(path.c_str(), FILE_ADD_FILE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (parent == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandle(parent, &info) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        ::CloseHandle(parent);
        return nullptr;
    }
    return parent;
}

/// Grant the process user full access from creation, with no inherited ACL.
bool create_private(const fs::path& dir, PSID user) {
    LPWSTR spelling = nullptr;
    if (ConvertSidToStringSidW(user, &spelling) == 0) {
        throw IoError("core::PrivateDir", "cannot encode the current user SID",
                      "run under a Windows account with a valid user SID");
    }
    const std::wstring sid(spelling);
    LocalFree(spelling);
    const std::wstring dacl = L"O:" + sid + L"D:P(A;OICI;FA;;;" + sid + L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(), SDDL_REVISION_1,
                                                             &descriptor, nullptr) == 0) {
        throw IoError("core::PrivateDir", "cannot build an owner-only security descriptor",
                      "run under a Windows account with a valid user SID");
    }
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const BOOL created = CreateDirectoryW(dir.c_str(), &attributes);
    LocalFree(descriptor);
    return created != 0;
}

bool owned_directory(HANDLE directory, PSID user) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(directory, &info) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return false;
    }
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(directory, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr,
                        nullptr, nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    const bool owned = EqualSid(owner, user) != 0;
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

/// Enumerate the locked handle. A path-based directory iterator may not
/// share DELETE access with the handle that protects the directory's name.
void clear_dir(HANDLE directory, const fs::path& path) {
    alignas(FILE_ID_BOTH_DIR_INFO) std::array<std::byte, 4096> buffer{};
    while (GetFileInformationByHandleEx(directory, FileIdBothDirectoryInfo, buffer.data(),
                                        static_cast<DWORD>(buffer.size())) != 0) {
        std::size_t offset = 0;
        for (;;) {
            const auto& entry =
                *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data() + offset);
            const std::wstring_view name(entry.FileName, entry.FileNameLength / sizeof(wchar_t));
            if (name != L"." && name != L"..") {
                std::error_code ec;
                fs::remove_all(path / fs::path(name), ec);
            }
            if (entry.NextEntryOffset == 0) {
                break;
            }
            offset += entry.NextEntryOffset;
        }
    }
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
#if defined(__APPLE__)
// Darwin inheritance can grant access beyond the 0700 mode.
bool staging_acl_is_private(int directory) {
    const Handle<std::remove_pointer_t<acl_t>, ::acl_free> acl(
        ::acl_get_fd_np(directory, ACL_TYPE_EXTENDED));
    return !acl && (errno == ENOENT || errno == ENOTSUP);
}
#endif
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
    // A POSIX ACL mask may differ from the owning group’s permissions.
    if (!missing) {
        throw IoError("core::replace_file",
                      path.string() + (has_acl ? " has an access control list"
                                               : ": cannot check its access control list"),
                      "edit it by hand to preserve its access rules");
    }
}
#endif

/// Preserves the mode, owner and access rules of the file being replaced.
void take_access(const fs::path& staged, const fs::path& dest, const fs::file_status& status) {
    std::error_code ec;
#if defined(_WIN32)
    constexpr SECURITY_INFORMATION dacl = DACL_SECURITY_INFORMATION;
    auto descriptor = detail::file_security(dest, OWNER_SECURITY_INFORMATION | dacl);
    auto replacement = detail::file_security(staged, OWNER_SECURITY_INFORMATION);
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision = 0;
    PSID owner = nullptr;
    PSID staged_owner = nullptr;
    BOOL defaulted = FALSE;
    if (descriptor.empty() || replacement.empty() ||
        !::GetSecurityDescriptorOwner(descriptor.data(), &owner, &defaulted) ||
        !::GetSecurityDescriptorOwner(replacement.data(), &staged_owner, &defaulted) ||
        owner == nullptr || staged_owner == nullptr ||
        !::GetSecurityDescriptorControl(descriptor.data(), &control, &revision)) {
        throw IoError("core::replace_file",
                      dest.string() + ": cannot preserve its owner and access rules",
                      "edit it by hand, or run as its owner");
    }
    const SECURITY_INFORMATION inheritance = (control & SE_DACL_PROTECTED) != 0
                                                 ? PROTECTED_DACL_SECURITY_INFORMATION
                                                 : UNPROTECTED_DACL_SECURITY_INFORMATION;
    SECURITY_INFORMATION security = dacl | inheritance;
    if (::EqualSid(owner, staged_owner) == 0) {
        alignas(TOKEN_USER) UserSid user{};
        if (!read_user_sid(user) ||
            (::EqualSid(owner, reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid) == 0 &&
             !detail::enabled_administrator_owner(owner))) {
            throw IoError("core::replace_file",
                          dest.string() + ": cannot preserve its owner and access rules",
                          "edit it by hand, or run as its owner");
        }
        security |= OWNER_SECURITY_INFORMATION;
    }
    if (!::SetFileSecurityW(staged.c_str(), security, descriptor.data())) {
        throw IoError("core::replace_file", dest.string() + ": cannot preserve its access rules",
                      "edit it by hand, or run as its owner");
    }
#else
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

#if defined(_WIN32)
bool owner_controls_recovery(void* handle, bool directory) {
    BY_HANDLE_FILE_INFORMATION info{};
    alignas(TOKEN_USER) UserSid user{};
    if (::GetFileInformationByHandle(handle, &info) == 0 ||
        ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || !read_user_sid(user)) {
        return false;
    }
    PSID owner = nullptr;
    ACL* dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (::GetSecurityInfo(handle, SE_FILE_OBJECT,
                          OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                          &dacl, nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    const auto sid = reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid;
    // Windows may assign ordinary new files to an elevated token's Administrators group.
    const bool safe = owner != nullptr &&
                      (::EqualSid(owner, sid) != 0 ||
                       (!directory && detail::enabled_administrator_owner(owner))) &&
                      detail::grants_only_owner_writes(dacl, sid);
    ::LocalFree(descriptor);
    return safe;
}
#endif

PrivateDir::PrivateDir(const fs::path& parent, std::string_view prefix) {
    std::error_code ec;
    const auto base = fs::canonical(parent, ec);
    if (ec) {
        throw IoError("core::PrivateDir", "cannot inspect staging parent " + parent.string(),
                      "check that the directory exists and is accessible");
    }
#if defined(_WIN32)
    alignas(TOKEN_USER) UserSid user{};
    if (!read_user_sid(user)) {
        throw IoError("core::PrivateDir", "cannot read the current user SID",
                      "run under a Windows account with a readable process token");
    }
    const auto sid = reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid;
    Handle<void, ::CloseHandle> locked_parent(open_parent(base));
    if (!locked_parent) {
        throw IoError("core::PrivateDir", "cannot open staging parent " + path_to_utf8(base),
                      "choose an accessible directory");
    }
#else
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
        if (!create_private(candidate, sid)) {
            continue;
        }
        // Hold the directory open without FILE_SHARE_DELETE so its name
        // stays put until it can be removed through this handle.
        directory_ = CreateFileW(
            candidate.c_str(),
            DELETE | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | READ_CONTROL,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (directory_ == INVALID_HANDLE_VALUE || !owned_directory(directory_, sid)) {
            if (directory_ != INVALID_HANDLE_VALUE) {
                CloseHandle(directory_);
            }
            directory_ = nullptr;
            break;
        }
        parent_ = locked_parent.release();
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
#if defined(__APPLE__)
        if (!staging_acl_is_private(directory_.get())) {
            ::unlinkat(parent_.get(), name.c_str(), AT_REMOVEDIR);
            throw IoError("core::PrivateDir",
                          "cannot verify an owner-only ACL for " + path_to_utf8(candidate),
                          "choose a directory without inherited access rules");
        }
#endif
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
    if (!keep_contents_ && same_directory(directory_, path_)) {
        clear_dir(directory_, path_);
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(directory_, FileDispositionInfo, &disposition,
                                   sizeof(disposition));
    }
    CloseHandle(directory_);
    CloseHandle(parent_);
#else
    struct stat held {};

    struct stat named {};

    const auto name = path_.filename();
    if (!keep_contents_ && ::fstat(directory_.get(), &held) == 0 &&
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
        if (!fs::is_regular_file(link)) {
            throw IoError("core::replace_file", dest.string() + " is not a regular file",
                          "choose a new path or an existing regular file");
        }
        take_access(staged, dest, link); // a 0600 file never becomes 0644
    }
    fs::rename(staged, dest, ec);
    if (ec) {
        throw IoError("core::replace_file", dest.string() + ": cannot replace it",
                      "check the directory is writable");
    }
}

void copy_file_access(const fs::path& staged, const fs::path& source) {
    std::error_code ec;
    const auto status = fs::symlink_status(source, ec);
    if (ec || !fs::is_regular_file(status)) {
        throw IoError("core::copy_file_access", source.string() + " is not a regular file",
                      "ensure the original is available and regular");
    }
    take_access(staged, source, status);
}

} // namespace ulsp::core
