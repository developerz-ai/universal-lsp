#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/private_dir.hpp"

#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "private_dir_security_win.hpp"

#include <windows.h>
#include <winternl.h>

#include <bit>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#if defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

namespace ulsp::core {

namespace {

namespace fs = std::filesystem;

void check_publication(const fs::path& dest, const std::error_code& ec) {
    if (ec == std::errc::file_exists) {
        throw FileExists("core::publish_new", path_to_utf8(dest) + " already exists",
                         "remove it first, or choose a new path");
    }
    if (ec) {
        throw IoError("core::publish_new",
                      path_to_utf8(dest) + ": cannot create it (" + ec.message() + ")",
                      "use a writable directory on a filesystem that supports no-clobber "
                      "rename or hard links");
    }
}

[[noreturn]] void publication_path_changed(const fs::path& dest) {
    throw IoError("core::PrivateDir",
                  "published file does not match the requested path " + path_to_utf8(dest),
                  "check whether the output directory moved before retrying");
}

bool basename(const fs::path& name) {
    return !name.empty() && name == name.filename() && name != "." && name != "..";
}

void require_basenames(const fs::path& staged_name, const fs::path& dest_name) {
    if (!basename(staged_name) || !basename(dest_name)) {
        throw IoError("core::PrivateDir",
                      "invalid stage or destination name " + path_to_utf8(staged_name) + " / " +
                          path_to_utf8(dest_name),
                      "pass one basename relative to the staging directory and one for its parent");
    }
}

#if defined(_WIN32)
std::error_code last_error() {
    return {static_cast<int>(::GetLastError()), std::system_category()};
}

std::error_code rename_in_parent(HANDLE directory, const fs::path& staged, HANDLE parent,
                                 const fs::path& dest, bool replace) {
    const auto name = dest.filename();
    auto basename = staged.native();
    constexpr auto max_basename = std::numeric_limits<USHORT>::max() / sizeof(wchar_t);
    if (basename.size() > max_basename || name.native().size() > max_basename) {
        return std::make_error_code(std::errc::filename_too_long);
    }
    const auto bytes = static_cast<USHORT>(basename.size() * sizeof(wchar_t));
    UNICODE_STRING relative{bytes, bytes, basename.data()};
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &relative, OBJ_CASE_INSENSITIVE, directory, nullptr);
    IO_STATUS_BLOCK status{};
    HANDLE source = nullptr;
    const auto result = ::NtCreateFile(
        &source, DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attributes, &status, nullptr,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_OPEN,
        FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, nullptr,
        0);
    if (result < 0) {
        return {static_cast<int>(::RtlNtStatusToDosError(result)), std::system_category()};
    }
    const Handle<void, ::CloseHandle> file(source);
    const auto name_bytes = name.native().size() * sizeof(wchar_t);
    const auto size = sizeof(FILE_RENAME_INFO) + name_bytes;
    std::vector<std::max_align_t> storage((size + sizeof(std::max_align_t) - 1) /
                                          sizeof(std::max_align_t));
    auto* info = std::construct_at(reinterpret_cast<FILE_RENAME_INFO*>(storage.data()));
    info->ReplaceIfExists = replace ? TRUE : FALSE;
    info->RootDirectory = parent;
    info->FileNameLength = static_cast<DWORD>(name_bytes);
    std::memcpy(info->FileName, name.c_str(), name_bytes + sizeof(wchar_t));
    // The Win32 wrapper can reject a relative RootDirectory. Use the same
    // native rename operation as the workspace marker publication.
    using NtSetFile = NTSTATUS(NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
    const auto set_file = std::bit_cast<NtSetFile>(
        ::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile"));
    if (set_file == nullptr) {
        return last_error();
    }
    constexpr ULONG rename_information = 10;
    const auto renamed =
        set_file(file.get(), &status, info, static_cast<ULONG>(size), rename_information);
    if (renamed < 0) {
        return {static_cast<int>(::RtlNtStatusToDosError(renamed)), std::system_category()};
    }
    if (!detail::same_named_file(file.get(), dest)) {
        publication_path_changed(dest);
    }
    return {};
}
#else
std::error_code rename_in_parent(int from, const fs::path& staged, int to, const fs::path& dest) {
#if defined(__linux__)
    if (::syscall(SYS_renameat2, from, staged.c_str(), to, dest.c_str(), RENAME_NOREPLACE) == 0) {
        return {};
    }
#elif defined(__APPLE__)
    if (::renameatx_np(from, staged.c_str(), to, dest.c_str(), RENAME_EXCL) == 0) {
        return {};
    }
#endif
#if defined(__linux__) || defined(__APPLE__)
    if (errno != ENOSYS && errno != EINVAL && errno != ENOTSUP) {
        return {errno, std::generic_category()};
    }
#endif
    // Older kernels and filesystems may still support an atomic hard link.
    if (::linkat(from, staged.c_str(), to, dest.c_str(), 0) != 0) {
        return {errno, std::generic_category()};
    }
    return {};
}
#endif

} // namespace

void PrivateDir::publish_new(const fs::path& staged_name, const fs::path& dest_name) const {
    require_basenames(staged_name, dest_name);
    const auto dest = requested_parent_ / dest_name;
#if defined(_WIN32)
    check_publication(dest,
                      rename_in_parent(directory_.get(), staged_name, parent_.get(), dest, false));
#else
    struct stat staged {};

    if (::fstatat(directory_.get(), staged_name.c_str(), &staged, AT_SYMLINK_NOFOLLOW) != 0) {
        check_publication(dest, {errno, std::generic_category()});
    }
    check_publication(dest,
                      rename_in_parent(directory_.get(), staged_name, parent_.get(), dest_name));

    struct stat named {};

    if (::lstat(dest.c_str(), &named) != 0 || named.st_dev != staged.st_dev ||
        named.st_ino != staged.st_ino) {
        publication_path_changed(dest);
    }
#endif
}

bool PrivateDir::parent_unchanged() const {
#if defined(_WIN32)
    // The open handle keeps the directory's own name: only a link can move.
    std::error_code ec;
    return fs::canonical(requested_parent_, ec) == path_.parent_path() && !ec;
#else
    struct stat opened {};

    struct stat named {};

    return ::fstat(parent_.get(), &opened) == 0 && ::stat(requested_parent_.c_str(), &named) == 0 &&
           opened.st_dev == named.st_dev && opened.st_ino == named.st_ino;
#endif
}

void PrivateDir::replace(const fs::path& staged_name, const fs::path& dest_name) const {
    require_basenames(staged_name, dest_name);
    const auto requested = requested_parent_ / dest_name;
    if (!parent_unchanged()) {
        throw IoError("core::PrivateDir::replace",
                      path_to_utf8(requested_parent_) + " no longer names the directory it did",
                      "check whether the directory moved before retrying");
    }
    // Inspected, and replaced, in the directory that was opened.
    const auto dest = path_.parent_path() / dest_name;
    std::error_code ec;
    const auto status = fs::symlink_status(dest, ec);
    if (status.type() == fs::file_type::not_found) {
        publish_new(staged_name, dest_name); // a file created since is kept
        return;
    }
    if (ec) {
        throw IoError("core::PrivateDir::replace",
                      path_to_utf8(requested) + ": cannot inspect it (" + ec.message() + ")",
                      "check the directory is accessible");
    }
    if (fs::is_symlink(status)) {
        throw IoError("core::PrivateDir::replace", path_to_utf8(requested) + " is a symbolic link",
                      "write to the file it points at, or remove the link");
    }
    if (!fs::is_regular_file(status)) {
        throw IoError("core::PrivateDir::replace",
                      path_to_utf8(requested) + " is not a regular file",
                      "choose a new path or an existing regular file");
    }
    copy_file_access(path_ / staged_name, dest); // a 0600 file never becomes 0644
#if defined(_WIN32)
    ec = when_free([&] {
        return rename_in_parent(directory_.get(), staged_name, parent_.get(), requested, true);
    });
#else
    struct stat staged {};

    if (::fstatat(directory_.get(), staged_name.c_str(), &staged, AT_SYMLINK_NOFOLLOW) != 0 ||
        ::renameat(directory_.get(), staged_name.c_str(), parent_.get(), dest_name.c_str()) != 0) {
        ec = {errno, std::generic_category()};
    }
#endif
    if (ec) {
        throw IoError("core::PrivateDir::replace",
                      path_to_utf8(requested) + ": cannot replace it (" + ec.message() + ")",
                      "check the directory is writable");
    }
#if !defined(_WIN32)
    struct stat named {};

    if (::lstat(requested.c_str(), &named) != 0 || named.st_dev != staged.st_dev ||
        named.st_ino != staged.st_ino) {
        publication_path_changed(requested);
    }
#endif
}

void publish_new(const fs::path& staged, const fs::path& dest) {
#if defined(_WIN32)
    check_publication(dest, when_free([&] {
                          return ::MoveFileExW(staged.c_str(), dest.c_str(), 0) == 0
                                     ? last_error()
                                     : std::error_code();
                      }));
#else
    check_publication(dest, rename_in_parent(AT_FDCWD, staged, AT_FDCWD, dest));
#endif
}

} // namespace ulsp::core
