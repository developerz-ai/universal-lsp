// core::OwnedDir on Windows: the directory is listed through its handle, and each
// entry is opened with NtCreateFile relative to that handle (RootDirectory),
// removed and renamed through the entry's own handle. No path is resolved again
// after `open` checked the directory, so retargeting a junction above it moves
// nothing.
#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/core/owned_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/private_dir.hpp"
#include "owned_read.hpp"

#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace ulsp::core {
namespace {

namespace fs = std::filesystem;

/// The entry `name` of `directory`, opened relative to its handle, never through
/// a reparse point, never a directory. Empty when it cannot be.
WinHandle open_child(HANDLE directory, std::string_view name, ACCESS_MASK access, ULONG share,
                     ULONG disposition, PSECURITY_DESCRIPTOR security = nullptr) {
    if (!detail::child_name(name)) {
        return {};
    }
    std::wstring wide = path_from_utf8(name).native();
    constexpr auto max_chars = std::numeric_limits<USHORT>::max() / sizeof(wchar_t);
    if (wide.size() > max_chars) {
        return {};
    }
    const auto bytes = static_cast<USHORT>(wide.size() * sizeof(wchar_t));
    UNICODE_STRING relative{bytes, bytes, wide.data()};
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &relative, OBJ_CASE_INSENSITIVE, directory, security);
    IO_STATUS_BLOCK status{};
    HANDLE file = nullptr;
    const NTSTATUS result = ::NtCreateFile(&file, access | SYNCHRONIZE, &attributes, &status,
                                           nullptr, FILE_ATTRIBUTE_NORMAL, share, disposition,
                                           FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT |
                                               FILE_SYNCHRONOUS_IO_NONALERT,
                                           nullptr, 0);
    return result < 0 ? WinHandle{} : own_handle(file);
}

/// Deletes the file `file` is open on (with DELETE access): its name goes now,
/// POSIX-style, where the filesystem can; at the last close elsewhere (FAT).
bool delete_open(HANDLE file) noexcept {
    FILE_DISPOSITION_INFO_EX posix{FILE_DISPOSITION_FLAG_DELETE |
                                   FILE_DISPOSITION_FLAG_POSIX_SEMANTICS};
    if (::SetFileInformationByHandle(file, FileDispositionInfoEx, &posix, sizeof(posix)) != 0) {
        return true;
    }
    FILE_DISPOSITION_INFO plain{TRUE};
    return ::SetFileInformationByHandle(file, FileDispositionInfo, &plain, sizeof(plain)) != 0;
}

/// Renames the file `file` is open on (with DELETE access) to `name` in
/// `directory`, replacing what is there: relative to the directory's handle.
bool rename_open(HANDLE file, HANDLE directory, std::string_view name) {
    const std::wstring wide = path_from_utf8(name).native();
    const auto name_bytes = wide.size() * sizeof(wchar_t);
    const auto size = sizeof(FILE_RENAME_INFO) + name_bytes;
    std::vector<std::max_align_t> storage((size + sizeof(std::max_align_t) - 1) /
                                          sizeof(std::max_align_t));
    auto* info = std::construct_at(reinterpret_cast<FILE_RENAME_INFO*>(storage.data()));
    info->ReplaceIfExists = TRUE;
    info->RootDirectory = directory;
    info->FileNameLength = static_cast<DWORD>(name_bytes);
    std::memcpy(info->FileName, wide.c_str(), name_bytes + sizeof(wchar_t));
    // The Win32 wrapper can reject a RootDirectory; the native call takes it
    // (FileRenameInformation is class 10), as core/private_publish.cpp does.
    using NtSetFile = NTSTATUS(NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
    const auto set_file = std::bit_cast<NtSetFile>(
        ::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile"));
    if (set_file == nullptr) {
        return false;
    }
    constexpr ULONG rename_information = 10;
    IO_STATUS_BLOCK status{};
    return set_file(file, &status, info, static_cast<ULONG>(size), rename_information) >= 0;
}

} // namespace

std::optional<OwnedDir> OwnedDir::open(const fs::path& path) {
    OwnedDir dir(path);
    // No FILE_SHARE_DELETE: while this is open the directory is neither renamed
    // nor removed. Its entries are reached through this handle, not its path.
    dir.handle_ = own_handle(
        ::CreateFileW(path.c_str(),
                      FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_ADD_FILE | READ_CONTROL |
                          FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!dir.handle_ || !owner_controls_recovery(dir.handle_.get(), true)) {
        return std::nullopt;
    }
    return dir;
}

std::vector<std::string>
OwnedDir::regular_files(const std::function<bool(std::string_view)>& wanted) const {
    std::vector<std::string> names;
    constexpr DWORD not_regular =
        FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE;
    alignas(FILE_ID_BOTH_DIR_INFO) std::array<std::byte, 16384> buffer{};
    FILE_INFO_BY_HANDLE_CLASS kind = FileIdBothDirectoryRestartInfo;
    while (::GetFileInformationByHandleEx(handle_.get(), kind, buffer.data(),
                                          static_cast<DWORD>(buffer.size())) != 0) {
        kind = FileIdBothDirectoryInfo;
        for (std::size_t offset = 0;;) {
            const auto& entry =
                *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data() + offset);
            const std::wstring wide(entry.FileName, entry.FileNameLength / sizeof(wchar_t));
            std::string name = path_to_utf8(fs::path(wide));
            if (wanted(name) && (entry.FileAttributes & not_regular) == 0) {
                names.push_back(std::move(name));
            }
            if (entry.NextEntryOffset == 0) {
                break;
            }
            offset += entry.NextEntryOffset;
        }
    }
    std::ranges::sort(names);
    return names;
}

std::optional<std::string> OwnedDir::read(std::string_view name, std::size_t max_bytes) const {
    const WinHandle file =
        open_child(handle_.get(), name, FILE_GENERIC_READ,
                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN);
    return file ? detail::read_open(file.get(), max_bytes, Part::head) : std::nullopt;
}

void OwnedDir::remove(std::string_view name) const noexcept {
    try {
        const WinHandle file =
            open_child(handle_.get(), name, DELETE | FILE_READ_ATTRIBUTES,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN);
        if (file) {
            (void)delete_open(file.get()); // refused: pruned at the next start
        }
    } catch (const std::exception&) {
        return; // no memory for a name: removed at the next prune
    }
}

void OwnedDir::replace(std::string_view name, std::string_view text) const {
    if (!detail::child_name(name)) {
        throw IoError("core::OwnedDir", "'" + std::string(name) + "' is not a name in a directory",
                      "pass one name, with no separator");
    }
    // Owner-only from creation, whatever the directory would have it inherit.
    const WinLocal security = owner_only_descriptor(false);
    const WinHandle file = open_child(handle_.get(), detail::staged_name(name),
                                      FILE_GENERIC_WRITE | DELETE, 0, FILE_CREATE, security.get());
    bool done = static_cast<bool>(file);
    for (std::string_view rest = text; done && !rest.empty();) {
        DWORD put = 0;
        const auto want = static_cast<DWORD>(std::min<std::size_t>(rest.size(), 1U << 30U));
        done = ::WriteFile(file.get(), rest.data(), want, &put, nullptr) != 0 && put > 0;
        rest.remove_prefix(done ? put : 0U);
    }
    done = done && rename_open(file.get(), handle_.get(), name);
    if (!done) {
        if (file) {
            (void)delete_open(file.get()); // through its handle: whatever its name now
        }
        throw IoError("core::OwnedDir",
                      "cannot replace '" + path_to_utf8(path_ / path_from_utf8(name)) + "'",
                      "make its directory writable, and free space on its disk");
    }
}

} // namespace ulsp::core

#endif // defined(_WIN32)
