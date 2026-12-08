// Publish a complete snapshot with one same-directory rename.
#ifdef _WIN32
// Request the Windows 10 handle-based rename flags from the SDK.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000002
#endif
#endif

#include "persistence.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <string>
#include <string_view>

#ifdef _WIN32
#include "persistence_replace_windows.hpp"
#else
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <vector>
#ifdef __APPLE__
#include <sys/acl.h>
#endif
#ifdef __linux__
#include <linux/fs.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#endif

#endif

#include <atomic>

#if defined(_WIN32) && defined(GRAPH_LITE_TEST_PUBLICATION_HOOK)
extern "C" void graph_lite_test_before_publication();
extern "C" void graph_lite_test_volume_flags(DWORD* flags);
#endif

namespace graph_lite::internal {
namespace {
template <class Char>
bool valid_basename(std::basic_string_view<Char> name) {
    if (name.empty() || (name.size() <= 2 && name.find_first_not_of('.') == name.npos))
        return false;
    std::string normalized;
    for (auto c : name) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<Char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            normalized += static_cast<char>(c);
        else if (c != '.' && c != '_' && c != '-')
            return false;
    }
    const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    return !normalized.starts_with("graphlite") &&
           !(normalized.size() >= 8 && normalized[0] == 'g' &&
             std::all_of(normalized.begin() + 1, normalized.begin() + 8, hex));
}
#ifndef _WIN32
// 0 when `gid` lists no supplementary member but the caller, EPERM when it
// lists anyone else, an errno when the lookup fails. Users whose primary group
// it is are not listed and not enumerable without scanning every account; in
// the user-private-group scheme there are none but the caller by construction.
int group_of_one(gid_t gid) {
    const long hint = ::sysconf(_SC_GETGR_R_SIZE_MAX);
    std::vector<char> buffer(hint > 0 ? static_cast<size_t>(hint) : 4096);

    struct group entry {};
    struct group* found = nullptr;
    int error = 0;
    while ((error = ::getgrgid_r(gid, &entry, buffer.data(), buffer.size(), &found)) == ERANGE)
        buffer.resize(buffer.size() * 2);
    if (error != 0)
        return error;
    if (found == nullptr || found->gr_mem == nullptr || found->gr_mem[0] == nullptr)
        return 0; // no entry, or no listed member: nobody else is in it
    const long user_hint = ::sysconf(_SC_GETPW_R_SIZE_MAX);
    std::vector<char> user_buffer(user_hint > 0 ? static_cast<size_t>(user_hint) : 4096);

    struct passwd user {};
    struct passwd* me = nullptr;
    while ((error = ::getpwuid_r(::geteuid(), &user, user_buffer.data(), user_buffer.size(),
                                 &me)) == ERANGE)
        user_buffer.resize(user_buffer.size() * 2);
    if (error != 0)
        return error;
    for (char** member = found->gr_mem; *member != nullptr; ++member)
        if (me == nullptr || std::strcmp(*member, me->pw_name) != 0)
            return EPERM;
    return 0;
}
#endif

} // namespace

int replace_file_atomically(const char* path, const std::vector<unsigned char>& bytes) {
#ifdef _WIN32
    // Resolve once so a current-directory change cannot separate staging from publication.
    const UINT codepage = AreFileApisANSI() ? CP_ACP : CP_OEMCP;
    const int length = MultiByteToWideChar(codepage, 0, path, -1, nullptr, 0);
    if (length == 0)
        return EINVAL;
    std::wstring input(static_cast<size_t>(length), L'\0');
    if (!MultiByteToWideChar(codepage, 0, path, -1, input.data(), length))
        return EINVAL;
    std::wstring_view supplied(input.c_str());
    if (supplied.size() >= 2 && supplied[1] == L':')
        supplied.remove_prefix(2);
    if (!valid_basename(supplied.substr(supplied.find_last_of(L"/\\") + 1)))
        return EINVAL;
    std::wstring absolute(32768, L'\0');
    wchar_t* basename = nullptr;
    const DWORD size = GetFullPathNameW(input.c_str(), static_cast<DWORD>(absolute.size()),
                                        absolute.data(), &basename);
    if (size == 0 || size >= absolute.size() || !basename || absolute.starts_with(L"\\\\.\\") ||
        !valid_basename(std::wstring_view(basename)))
        return EINVAL;
    const std::wstring parent(absolute.data(), static_cast<size_t>(basename - absolute.data()));
    const std::wstring name(basename);

    // Pin the destination directory. A handle names one directory object, so from
    // here on a junction retargeted inside `parent` can neither move the staged file
    // nor redirect the publication into another directory.
    HandleOwner directory;
    directory.handle = CreateFileW(parent.c_str(),
                                   FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_ADD_FILE |
                                       FILE_DELETE_CHILD | FILE_READ_ATTRIBUTES | READ_CONTROL,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (directory.handle == INVALID_HANDLE_VALUE)
        return EIO;
    DWORD volume_flags = 0;
    if (!GetVolumeInformationByHandleW(directory.handle, nullptr, 0, nullptr, nullptr,
                                       &volume_flags, nullptr, 0))
        return EIO;
#ifdef GRAPH_LITE_TEST_PUBLICATION_HOOK
    graph_lite_test_volume_flags(&volume_flags);
#endif
    // FAT and exFAT ignore DACLs, exposing staging bytes before publication.
    if ((volume_flags & FILE_PERSISTENT_ACLS) == 0)
        return EPERM;

    // Never copy destination permissions: neither a name nor its security can be
    // locked against concurrent changes by checking an already open handle.
    // Publication below atomically refuses every existing directory entry.
    LocalBlock owned;
    PACL dacl = nullptr;
    SECURITY_DESCRIPTOR staging_security{};
    if (const int error = owner_only_dacl(&owned, &dacl); error != 0)
        return error;
    if (!InitializeSecurityDescriptor(&staging_security, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&staging_security, TRUE, dacl, FALSE) ||
        !SetSecurityDescriptorControl(&staging_security, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
        return EPERM;

    static std::atomic<unsigned long long> sequence{0};
    HandleOwner staged;
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        char suffix[16];
        std::snprintf(suffix, sizeof(suffix), "G%07X",
                      static_cast<unsigned>(
                          (GetCurrentProcessId() * 131ULL + sequence.fetch_add(1)) & 0x0fffffff));
        std::wstring temporary;
        temporary.append(suffix, suffix + 8);
        staged.handle = INVALID_HANDLE_VALUE;
        // A load or another save can open the published name before our CloseHandle.
        const NTSTATUS created =
            open_beneath(directory.handle, temporary,
                         GENERIC_WRITE | DELETE | READ_CONTROL | WRITE_DAC | SYNCHRONIZE,
                         FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_CREATE,
                         FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, &staged.handle,
                         &staging_security);
        if (NT_SUCCESS(created))
            break;
        const DWORD collision = RtlNtStatusToDosError(created);
        if (collision != ERROR_FILE_EXISTS && collision != ERROR_ALREADY_EXISTS)
            return EIO;
    }
    if (staged.handle == INVALID_HANDLE_VALUE)
        return EEXIST;
    const auto abort = [&] {
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(staged.handle, FileDispositionInfo, &disposition,
                                   sizeof(disposition));
        CloseHandle(staged.handle);
        staged.handle = INVALID_HANDLE_VALUE;
        return EIO;
    };
    size_t written = 0;
    while (written < bytes.size()) {
        const size_t remaining = bytes.size() - written;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, MAXDWORD));
        DWORD count = 0;
        if (!WriteFile(staged.handle, bytes.data() + written, chunk, &count, nullptr) || count == 0)
            return abort();
        written += count;
    }
    if (!FlushFileBuffers(staged.handle))
        return abort();
#ifdef GRAPH_LITE_TEST_PUBLICATION_HOOK
    graph_lite_test_before_publication();
#endif
    if (!publish_beneath(staged.handle, directory.handle, name))
        return abort();
    CloseHandle(staged.handle);
    staged.handle = INVALID_HANDLE_VALUE;
    return 0;
#else
    const std::string target(path);
    const size_t slash = target.find_last_of('/');
    const std::string parent = slash == std::string::npos ? "."
                               : slash == 0               ? "/"
                                                          : target.substr(0, slash);
    const std::string name = slash == std::string::npos ? target : target.substr(slash + 1);
    if (!valid_basename(std::string_view(name)))
        return EINVAL;
    const int directory = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0)
        return errno;

    struct DirectoryOwner {
        int fd;

        ~DirectoryOwner() {
            if (fd >= 0)
                ::close(fd);
        }
    } owner{directory};

    // Cleanup by name is safe only when untrusted users cannot rename entries.
    // Group write is tolerated for the caller's own primary group only, and
    // only while that group lists no member but the caller: that is the
    // user-private-group scheme a umask of 0002 assumes, where every directory
    // the caller creates is group-writable by a group of one. A shared primary
    // group (staff, users) is refused. With a POSIX ACL the group bits are the
    // ACL mask, which also grants named users and groups, so group write plus
    // an ACL is refused.
    struct stat parent_info {};

    if (::fstat(directory, &parent_info) != 0)
        return errno;
    if (parent_info.st_uid != ::geteuid() || (parent_info.st_mode & 0002) != 0)
        return EPERM;
    if ((parent_info.st_mode & 0020) != 0) {
        if (parent_info.st_gid != ::getegid())
            return EPERM;
        if (const int error = group_of_one(parent_info.st_gid); error != 0)
            return error;
#ifdef __linux__
        if (::fgetxattr(directory, "system.posix_acl_access", nullptr, 0) >= 0)
            return EPERM;
        if (errno != ENODATA && errno != ENOTSUP)
            return errno;
#endif
    }
#ifdef __APPLE__
    acl_t parent_acl = ::acl_get_fd_np(directory, ACL_TYPE_EXTENDED);
    if (parent_acl != nullptr) {
        ::acl_free(parent_acl);
        return EPERM;
    }
    if (errno != ENOENT)
        return errno;
#endif

    static std::atomic<unsigned long long> sequence{0};
    std::string temporary;
    int staging = -1;
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        char short_name[9];
        std::snprintf(short_name, sizeof(short_name), "G%07X",
                      static_cast<unsigned>((static_cast<unsigned long long>(::getpid()) * 131 +
                                             sequence.fetch_add(1)) &
                                            0x0fffffff));
        temporary = short_name;
        if (::mkdirat(directory, temporary.c_str(), 0700) != 0) {
            if (errno == EEXIST)
                continue;
            break;
        }
        staging =
            ::openat(directory, temporary.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (staging < 0) {
            const int error = errno;
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return error;
        }

        struct stat staged_dir {
        }, destination{};

        if (::fstat(staging, &staged_dir) != 0) {
            const int error = errno;
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return error;
        }
        if (staged_dir.st_uid != ::geteuid() || (staged_dir.st_mode & 0077) != 0) {
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return EPERM;
        }
#ifdef __APPLE__
        // Mode bits do not restrict a macOS extended ACL. Refuse inherited
        // entries rather than clearing them after another user could enter.
        acl_t acl = ::acl_get_fd_np(staging, ACL_TYPE_EXTENDED);
        if (acl != nullptr) {
            ::acl_free(acl);
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return EPERM;
        }
        if (errno != ENOENT) {
            const int error = errno;
            ::close(staging);
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            return error;
        }
#endif
        if (::fstatat(directory, name.c_str(), &destination, AT_SYMLINK_NOFOLLOW) == 0 &&
            destination.st_dev == staged_dir.st_dev && destination.st_ino == staged_dir.st_ino) {
            ::close(staging);
            staging = -1;
            ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
            continue;
        }
        break;
    }
    if (staging < 0) {
        const int error = errno == 0 ? EEXIST : errno;
        return error;
    }
    int fd = ::openat(staging, "snapshot", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    const bool created = fd >= 0;
    auto abort = [&](int error) {
        if (fd >= 0)
            ::close(fd);
        if (created)
            ::unlinkat(staging, "snapshot", 0);
        ::close(staging);
        ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
        return error;
    };
    if (fd < 0)
        return abort(errno);

#ifdef __APPLE__
    // macOS has no acl_delete_fd_np (that is FreeBSD): clearing the extended ACL
    // is setting an empty one.
    {
        acl_t empty = ::acl_init(0);
        if (empty == nullptr)
            return abort(errno);
        const int cleared = ::acl_set_fd_np(fd, empty, ACL_TYPE_EXTENDED);
        const int acl_error = errno;
        ::acl_free(empty);
        if (cleared != 0 && acl_error != ENOENT)
            return abort(acl_error);
    }
#endif

    struct stat destination {};

    const bool existing =
        ::fstatat(directory, name.c_str(), &destination, AT_SYMLINK_NOFOLLOW) == 0;
    if (existing) {
        if (!S_ISREG(destination.st_mode) || destination.st_uid != ::geteuid() ||
            (destination.st_mode & 0077) != 0)
            return abort(EPERM);
#ifdef __APPLE__
        const int old = ::openat(directory, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (old < 0)
            return abort(errno);
        acl_t acl = ::acl_get_fd_np(old, ACL_TYPE_EXTENDED);
        const int acl_error = errno;
        ::close(old);
        if (acl != nullptr) {
            ::acl_free(acl);
            return abort(EPERM);
        }
        if (acl_error != ENOENT)
            return abort(acl_error);
#endif
        if (::fchmod(fd, destination.st_mode & 0600) != 0)
            return abort(errno);
    } else if (errno != ENOENT) {
        return abort(errno);
    }
    size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (n <= 0)
            return abort(n == 0 ? EIO : errno);
        written += static_cast<size_t>(n);
    }
#ifdef __APPLE__
    if (::fcntl(fd, F_FULLFSYNC) != 0)
#else
    if (::fsync(fd) != 0)
#endif
        return abort(errno);
    if (::close(fd) != 0) {
        fd = -1;
        return abort(errno);
    }
    fd = -1;
    if (existing) {
        if (::renameat(staging, "snapshot", directory, name.c_str()) != 0)
            return abort(errno);
    } else {
#ifdef __linux__
        if (::syscall(SYS_renameat2, staging, "snapshot", directory, name.c_str(),
                      RENAME_NOREPLACE) != 0)
            return abort(errno);
#else
        if (::linkat(staging, "snapshot", directory, name.c_str(), 0) != 0)
            return abort(errno);
        if (::unlinkat(staging, "snapshot", 0) != 0)
            return abort(errno);
#endif
    }
    ::close(staging);
    ::unlinkat(directory, temporary.c_str(), AT_REMOVEDIR);
#ifdef __APPLE__
    const int result = ::fcntl(directory, F_FULLFSYNC) == 0 ? 0 : errno;
#else
    const int result = ::fsync(directory) == 0 ? 0 : errno;
#endif
    return result;
#endif
}
} // namespace graph_lite::internal
