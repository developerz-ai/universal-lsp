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
#include "private_dir_acl_linux.hpp"
#elif defined(__APPLE__)
#include "private_dir_acl_mac.hpp"
#endif
#include "private_dir_parent.hpp"
#endif

namespace ulsp::core {

namespace fs = std::filesystem;

namespace {

#if defined(_WIN32)
using UserSid = std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE>;

bool read_user_sid(UserSid& data) {
    HANDLE raw = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw) == 0) {
        return false;
    }
    const WinHandle token = own_handle(raw);
    DWORD bytes = 0;
    return GetTokenInformation(token.get(), TokenUser, data.data(), static_cast<DWORD>(data.size()),
                               &bytes) != 0;
}

/// Empty when `path` is not a directory itself (a link to one is not).
WinHandle open_parent(const fs::path& path) {
    WinHandle parent = own_handle(
        ::CreateFileW(path.c_str(), FILE_ADD_FILE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!parent) {
        return parent;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandle(parent.get(), &info) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        parent.reset();
    }
    return parent;
}

/// Grant the process user full access from creation, with no inherited ACL.
bool create_private(const fs::path& dir) {
    const WinLocal descriptor = owner_only_descriptor(true);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor.get(), FALSE};
    return CreateDirectoryW(dir.c_str(), &attributes) != 0;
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
    const WinLocal owned_descriptor(descriptor);
    return EqualSid(owner, user) != 0;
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
/// Remove contents by descriptor, never by following links or reopening the
/// staging directory's name. fdopendir takes ownership of its descriptor.
void clear_dir(int fd) noexcept {
    UniqueFd scan(::openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (!scan.valid()) {
        return;
    }
    const Handle<DIR, ::closedir> dir(::fdopendir(scan.get()));
    if (dir == nullptr) {
        return;
    }
    static_cast<void>(scan.release());
    while (const auto* entry = ::readdir(dir.get())) {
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
        throw IoError("core::copy_file_access",
                      path_to_utf8(dest) + ": cannot preserve its owner and access rules",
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
            throw IoError("core::copy_file_access",
                          path_to_utf8(dest) + ": cannot preserve its owner and access rules",
                          "edit it by hand, or run as its owner");
        }
        security |= OWNER_SECURITY_INFORMATION;
    }
    if (!::SetFileSecurityW(staged.c_str(), security, descriptor.data())) {
        throw IoError("core::copy_file_access",
                      path_to_utf8(dest) + ": cannot preserve its access rules",
                      "edit it by hand, or run as its owner");
    }
#else
    struct stat was {};

    struct stat now {};

    if (::stat(dest.c_str(), &was) != 0 || ::stat(staged.c_str(), &now) != 0 ||
        ((was.st_uid != now.st_uid || was.st_gid != now.st_gid) &&
         ::chown(staged.c_str(), was.st_uid, was.st_gid) != 0)) {
        throw IoError("core::copy_file_access",
                      path_to_utf8(dest) + ": cannot preserve its owner and group",
                      "edit it by hand, or run as its owner");
    }
#if defined(__linux__) || defined(__APPLE__)
    // Before the mode: the group bits of a file with a POSIX ACL are the ACL's
    // mask, and alone they would give the owning group what the ACL does not.
    if (!detail::copy_acl(dest, staged)) {
        throw IoError("core::copy_file_access",
                      path_to_utf8(dest) + ": cannot preserve its access control list (" +
                          std::system_category().message(errno) + ")",
                      "edit it by hand to preserve its access rules");
    }
#endif
#endif
    fs::permissions(staged, status.permissions(), ec);
    if (ec) {
        throw IoError("core::copy_file_access",
                      "cannot give " + path_to_utf8(staged) + " the mode of " + path_to_utf8(dest),
                      "check the directory is writable");
    }
}

} // namespace

#if defined(_WIN32)
WinLocal owner_only_descriptor(bool directory) {
    alignas(TOKEN_USER) UserSid user{};
    LPWSTR spelling = nullptr;
    if (!read_user_sid(user) ||
        ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, &spelling) ==
            0) {
        throw IoError("core::owner_only_descriptor", "cannot encode the current user SID",
                      "run under a Windows account with a valid user SID");
    }
    const WinLocal owned_spelling(spelling);
    const std::wstring sid(spelling);
    // P: nothing inherited; OICI: what is created inside gets the same.
    const std::wstring dacl =
        L"O:" + sid + L"D:P(A;" + (directory ? L"OICI" : L"") + L";FA;;;" + sid + L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(), SDDL_REVISION_1,
                                                             &descriptor, nullptr) == 0) {
        throw IoError("core::owner_only_descriptor",
                      "cannot build an owner-only security descriptor",
                      "run under a Windows account with a valid user SID");
    }
    return WinLocal(descriptor);
}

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
    const WinLocal owned_descriptor(descriptor);
    const auto sid = reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid;
    // Windows may assign ordinary new files to an elevated token's Administrators group.
    return owner != nullptr &&
           (::EqualSid(owner, sid) != 0 ||
            (!directory && detail::enabled_administrator_owner(owner))) &&
           detail::grants_only_owner_writes(dacl, sid);
}
#endif

std::error_code writing_refused([[maybe_unused]] const fs::path& dir) {
#if !defined(_WIN32)
    if (::access(dir.c_str(), W_OK | X_OK) != 0) {
        return {errno, std::generic_category()};
    }
#endif
    return {};
}

bool owned_by_user(const fs::path& dir) {
#if defined(_WIN32)
    const WinHandle held = own_handle(::CreateFileW(
        dir.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    alignas(TOKEN_USER) UserSid user{};
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!held || !read_user_sid(user) ||
        ::GetSecurityInfo(held.get(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr,
                          nullptr, nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    const WinLocal owned_descriptor(descriptor);
    const auto sid = reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid;
    // What an elevated account creates belongs to the Administrators group.
    return owner != nullptr &&
           (::EqualSid(owner, sid) != 0 || detail::enabled_administrator_owner(owner));
#else
    struct stat info {};

    return ::lstat(dir.c_str(), &info) == 0 && info.st_uid == ::geteuid();
#endif
}

PrivateDir::PrivateDir(const fs::path& parent, std::string_view prefix) {
    std::error_code ec;
    const auto base = fs::canonical(parent, ec);
    if (!ec) {
        requested_parent_ = fs::absolute(parent, ec);
    }
    if (ec) {
        throw IoError("core::PrivateDir", "cannot inspect staging parent " + path_to_utf8(parent),
                      "check that the directory exists and is accessible");
    }
#if defined(_WIN32)
    alignas(TOKEN_USER) UserSid user{};
    if (!read_user_sid(user)) {
        throw IoError("core::PrivateDir", "cannot read the current user SID",
                      "run under a Windows account with a readable process token");
    }
    const auto sid = reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid;
    parent_ = open_parent(base);
    if (!parent_) {
        throw IoError("core::PrivateDir", "cannot open staging parent " + path_to_utf8(base),
                      "choose an accessible directory");
    }
#else
    detail::require_stable_parent(base);
    parent_ = UniqueFd(::open(base.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!parent_.valid()) {
        throw IoError("core::PrivateDir", "cannot open staging parent " + path_to_utf8(base),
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
        directory_ = own_handle(CreateFileW(
            candidate.c_str(),
            DELETE | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | READ_CONTROL,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!directory_) {
            break; // stays, empty: by name, this could remove another directory
        }
        if (!owned_directory(directory_.get(), sid)) {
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
#if defined(__APPLE__)
        if (!detail::staging_acl_is_private(directory_.get())) {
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
    throw IoError("core::PrivateDir",
                  "cannot create a private directory in " + path_to_utf8(parent),
                  "check that the directory exists and is writable");
}

PrivateDir::~PrivateDir() {
#if defined(_WIN32)
    // The open handle locks the root name. Remove its children first, then
    // mark the directory itself for deletion and close the handle.
    if (!keep_contents_ && detail::same_named_file(directory_.get(), path_)) {
        clear_dir(directory_.get(), path_);
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(directory_.get(), FileDispositionInfo, &disposition,
                                   sizeof(disposition));
    }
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

std::error_code create_private_directories(const fs::path& dir) {
    std::error_code ec;
    if (fs::is_directory(dir, ec)) {
        return {};
    }
    if (const auto parent = dir.parent_path(); !parent.empty() && parent != dir) {
        if (ec = create_private_directories(parent); ec) {
            return ec;
        }
    }
    ec.clear();
#if defined(_WIN32)
    // Owner and list set at creation: an inherited list, or an elevated token's
    // Administrators as owner, is what owner_controls_recovery refuses.
    try {
        if (!create_private(dir)) {
            const DWORD failed = ::GetLastError();
            std::error_code ignored;
            if (failed == ERROR_ALREADY_EXISTS && fs::is_directory(dir, ignored)) {
                return {}; // another process made it meanwhile
            }
            ec = {static_cast<int>(failed), std::system_category()};
        }
    } catch (const IoError&) {
        return std::make_error_code(std::errc::permission_denied);
    }
#else
    if (::mkdir(dir.c_str(), S_IRWXU) != 0) {
        ec = {errno, std::generic_category()};
        std::error_code ignored;
        if (ec == std::errc::file_exists && fs::is_directory(dir, ignored)) {
            return {}; // another process made it meanwhile
        }
        return ec;
    }

    struct stat made {};

    // A umask can take the owner's own bits. Not by descriptor: such a directory
    // cannot be opened.
    if (::lstat(dir.c_str(), &made) != 0 ||
        ((made.st_mode & S_IRWXU) != S_IRWXU &&
         ::fchmodat(AT_FDCWD, dir.c_str(), S_IRWXU, AT_SYMLINK_NOFOLLOW) != 0)) {
        ec = {errno, std::generic_category()};
    }
#endif
    return ec;
}

void copy_file_access(const fs::path& staged, const fs::path& source) {
    std::error_code ec;
    const auto status = fs::symlink_status(source, ec);
    if (ec || !fs::is_regular_file(status)) {
        throw IoError("core::copy_file_access", path_to_utf8(source) + " is not a regular file",
                      "ensure the original is available and regular");
    }
    take_access(staged, source, status);
}

#if defined(_WIN32)
void copy_directory_access(const fs::path& made, const fs::path& source) {
    std::error_code ec;
    const auto status = fs::symlink_status(source, ec);
    if (ec || !fs::is_directory(status)) {
        throw IoError("core::copy_directory_access", path_to_utf8(source) + " is no directory",
                      "ensure the original is available");
    }
    take_access(made, source, status);
}
#endif

} // namespace ulsp::core
