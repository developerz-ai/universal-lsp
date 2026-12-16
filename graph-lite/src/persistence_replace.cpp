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

#include "owned.hpp"
#include "persistence.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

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

// 0 when the open file or directory carries no extended ACL, which on macOS
// can grant what the mode bits do not show; EPERM when it does, an errno when
// that cannot be told. Other systems have none.
int no_extended_acl(int fd) {
#ifdef __APPLE__
    const Acl acl(::acl_get_fd_np(fd, ACL_TYPE_EXTENDED));
    if (acl) {
        // A handle with no entries is how some filesystems report no ACL; it
        // grants nothing. Only a real entry can grant what the mode hides.
        acl_entry_t entry = nullptr;
        return ::acl_get_entry(acl.get(), ACL_FIRST_ENTRY, &entry) == 0 ? EPERM : 0;
    }
    // NULL means no ACL for these errnos: ENOENT for lookups, EINVAL or
    // ENOTSUP for descriptors on filesystems without extended ACLs.
    // EOPNOTSUPP aliases ENOTSUP on Darwin. Anything else cannot be told.
    const int error = errno;
    return error == ENOENT || error == EINVAL || error == ENOTSUP ? 0 : error;
#else
    (void)fd;
    return 0;
#endif
}

// The private directory a save writes in, and the file inside it. Dying takes
// both away, whatever step the save stopped at; every error is read before the
// cleanup runs, so it is the one the caller sees.
class Staging {
public:
    // `name` was just created under `parent`.
    Staging(int parent, std::string name) noexcept : parent_(parent), name_(std::move(name)) {}

    ~Staging() { remove(); }

    Staging(const Staging&) = delete;
    Staging& operator=(const Staging&) = delete;
    Staging(Staging&&) = delete;
    Staging& operator=(Staging&&) = delete;

    [[nodiscard]] int directory() const noexcept { return directory_.get(); }

    [[nodiscard]] int file() const noexcept { return file_.get(); }

    // Both: 0, or the errno of the refusal.
    [[nodiscard]] int open_directory() noexcept {
        directory_.reset(
            ::openat(parent_, name_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        return directory_ ? 0 : errno;
    }

    [[nodiscard]] int create_file() noexcept {
        file_.reset(
            ::openat(directory_.get(), kFile, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
        if (!file_)
            return errno;
        file_exists_ = true;
        return 0;
    }

    // Closes the written file and reports it: a write may fail as late as here.
    [[nodiscard]] int close_file() noexcept { return ::close(file_.release()) == 0 ? 0 : errno; }

    // The file left for its published name; only the directory is left to remove.
    void file_published() noexcept { file_exists_ = false; }

    void remove() noexcept {
        if (name_.empty())
            return;
        file_.reset();
        if (file_exists_)
            ::unlinkat(directory_.get(), kFile, 0);
        directory_.reset();
        ::unlinkat(parent_, name_.c_str(), AT_REMOVEDIR);
        name_.clear();
    }

    static constexpr const char* kFile = "snapshot";

private:
    int parent_; // not owned: the pinned destination directory, which outlives this
    std::string name_;
    Fd directory_;
    Fd file_;
    bool file_exists_ = false;
};

// 0 when only the caller can create or rename entries in the directory:
// cleanup by name is safe only then. Group write is tolerated for the caller's
// own primary group only, and only while that group lists no member but the
// caller: that is the user-private-group scheme a umask of 0002 assumes, where
// every directory the caller creates is group-writable by a group of one. A
// shared primary group (staff, users) is refused. With a POSIX ACL the group
// bits are the ACL mask, which also grants named users and groups, so group
// write plus an ACL is refused.
int private_to_caller(int directory) {
    struct stat info {};

    if (::fstat(directory, &info) != 0)
        return errno;
    if (info.st_uid != ::geteuid() || (info.st_mode & 0002) != 0)
        return EPERM;
    if ((info.st_mode & 0020) != 0) {
        if (info.st_gid != ::getegid())
            return EPERM;
        if (const int error = group_of_one(info.st_gid); error != 0)
            return error;
#ifdef __linux__
        if (::fgetxattr(directory, "system.posix_acl_access", nullptr, 0) >= 0)
            return EPERM;
        if (errno != ENODATA && errno != ENOTSUP)
            return errno;
#endif
    }
    return no_extended_acl(directory);
}

// A fresh staging directory under `parent`, owner-only and not the entry the
// save will publish as `target`. 0, or an errno with nothing left behind once
// `out` dies.
int open_staging(int parent, const std::string& target, std::optional<Staging>& out) {
    static std::atomic<unsigned long long> sequence{0};
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        char short_name[9];
        std::snprintf(short_name, sizeof(short_name), "G%07X",
                      static_cast<unsigned>((static_cast<unsigned long long>(::getpid()) * 131 +
                                             sequence.fetch_add(1)) &
                                            0x0fffffff));
        std::string name(short_name); // before the entry exists: it may allocate
        if (::mkdirat(parent, name.c_str(), 0700) != 0) {
            if (errno == EEXIST)
                continue;
            return errno;
        }
        Staging& staging = out.emplace(parent, std::move(name));
        if (const int error = staging.open_directory(); error != 0)
            return error;

        struct stat staged {
        }, destination{};

        if (::fstat(staging.directory(), &staged) != 0)
            return errno;
        if (staged.st_uid != ::geteuid() || (staged.st_mode & 0077) != 0)
            return EPERM;
        // Mode bits do not restrict a macOS extended ACL. Refuse inherited
        // entries rather than clearing them after another user could enter.
        if (const int error = no_extended_acl(staging.directory()); error != 0)
            return error;
        if (::fstatat(parent, target.c_str(), &destination, AT_SYMLINK_NOFOLLOW) != 0 ||
            destination.st_dev != staged.st_dev || destination.st_ino != staged.st_ino)
            return 0;
        out.reset(); // a case-folding filesystem made them one entry: next name
    }
    return EEXIST;
}

// Whether `name` exists, and that replacing it with the staged file keeps its
// permissions: the caller's own regular file, open to nobody else.
int match_destination(int directory, const char* name, int file, bool* existing) {
    struct stat destination {};

    *existing = ::fstatat(directory, name, &destination, AT_SYMLINK_NOFOLLOW) == 0;
    if (!*existing)
        return errno == ENOENT ? 0 : errno;
    if (!S_ISREG(destination.st_mode) || destination.st_uid != ::geteuid() ||
        (destination.st_mode & 0077) != 0)
        return EPERM;
#ifdef __APPLE__
    {
        const Fd old(::openat(directory, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!old)
            return errno;
        if (const int error = no_extended_acl(old.get()); error != 0)
            return error;
    }
#endif
    return ::fchmod(file, destination.st_mode & 0600) == 0 ? 0 : errno;
}

// Bytes and metadata to the device, not only to its cache where the system
// tells the two apart.
int flush(int fd) noexcept {
#ifdef __APPLE__
    return ::fcntl(fd, F_FULLFSYNC) == 0 ? 0 : errno;
#else
    return ::fsync(fd) == 0 ? 0 : errno;
#endif
}

int write_all(int fd, const std::vector<unsigned char>& bytes) noexcept {
    size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (n <= 0)
            return n == 0 ? EIO : errno;
        written += static_cast<size_t>(n);
    }
    return 0;
}

// One rename over a destination that exists; a publication that refuses to
// overwrite when there was none, so a competing creator's file survives.
int publish(Staging& staging, int directory, const char* name, bool existing) noexcept {
    if (existing) {
        if (::renameat(staging.directory(), Staging::kFile, directory, name) != 0)
            return errno;
    } else {
#ifdef __linux__
        if (::syscall(SYS_renameat2, staging.directory(), Staging::kFile, directory, name,
                      RENAME_NOREPLACE) != 0)
            return errno;
#else
        if (::linkat(staging.directory(), Staging::kFile, directory, name, 0) != 0)
            return errno;
        if (::unlinkat(staging.directory(), Staging::kFile, 0) != 0)
            return errno;
#endif
    }
    staging.file_published();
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
    const FileHandle directory(
        CreateFileW(parent.c_str(),
                    FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_ADD_FILE | FILE_DELETE_CHILD |
                        FILE_READ_ATTRIBUTES | READ_CONTROL,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!directory)
        return EIO;
    DWORD volume_flags = 0;
    if (!GetVolumeInformationByHandleW(directory.get(), nullptr, 0, nullptr, nullptr, &volume_flags,
                                       nullptr, 0))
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
    StagedFile staged;
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        char suffix[16];
        std::snprintf(suffix, sizeof(suffix), "G%07X",
                      static_cast<unsigned>(
                          (GetCurrentProcessId() * 131ULL + sequence.fetch_add(1)) & 0x0fffffff));
        std::wstring temporary;
        temporary.append(suffix, suffix + 8);
        HANDLE raw = INVALID_HANDLE_VALUE;
        // A load or another save can open the published name before our CloseHandle.
        const NTSTATUS created = open_beneath(
            directory.get(), temporary,
            GENERIC_WRITE | DELETE | READ_CONTROL | WRITE_DAC | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_CREATE,
            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, &raw, &staging_security);
        if (NT_SUCCESS(created)) {
            staged.adopt(raw);
            break;
        }
        const DWORD collision = RtlNtStatusToDosError(created);
        if (collision != ERROR_FILE_EXISTS && collision != ERROR_ALREADY_EXISTS)
            return EIO;
    }
    if (!staged.created())
        return EEXIST;
    size_t written = 0;
    while (written < bytes.size()) {
        const size_t remaining = bytes.size() - written;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, MAXDWORD));
        DWORD count = 0;
        if (!WriteFile(staged.get(), bytes.data() + written, chunk, &count, nullptr) || count == 0)
            return EIO;
        written += count;
    }
    if (!FlushFileBuffers(staged.get()))
        return EIO;
#ifdef GRAPH_LITE_TEST_PUBLICATION_HOOK
    graph_lite_test_before_publication();
#endif
    if (!publish_beneath(staged.get(), directory.get(), name))
        return EIO;
    staged.published();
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
    const Fd directory(::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (!directory)
        return errno;
    if (const int error = private_to_caller(directory.get()); error != 0)
        return error;

    std::optional<Staging> staging;
    if (const int error = open_staging(directory.get(), name, staging); error != 0)
        return error;
    if (!staging)
        return EIO;
    if (const int error = staging->create_file(); error != 0)
        return error;
#ifdef __APPLE__
    // macOS has no acl_delete_fd_np (that is FreeBSD): clearing the extended ACL
    // is setting an empty one. A new file normally has none, and setting an
    // empty ACL where there is nothing to clear fails on some filesystems.
    const int acl_error = no_extended_acl(staging->file());
    if (acl_error == EPERM) {
        const Acl empty(::acl_init(0));
        if (!empty)
            return errno;
        if (::acl_set_fd_np(staging->file(), empty.get(), ACL_TYPE_EXTENDED) != 0)
            return errno;
        if (const int remaining = no_extended_acl(staging->file()); remaining != 0)
            return remaining;
    } else if (acl_error != 0) {
        return acl_error;
    }
#endif
    bool existing = false;
    if (const int error =
            match_destination(directory.get(), name.c_str(), staging->file(), &existing);
        error != 0)
        return error;
    if (const int error = write_all(staging->file(), bytes); error != 0)
        return error;
    if (const int error = flush(staging->file()); error != 0)
        return error;
    if (const int error = staging->close_file(); error != 0)
        return error;
    if (const int error = publish(*staging, directory.get(), name.c_str(), existing); error != 0)
        return error;
    staging->remove();
    return flush(directory.get()); // after the removal: one sync covers both
#endif
}
} // namespace graph_lite::internal
