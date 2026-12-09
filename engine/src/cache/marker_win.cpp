#ifdef _WIN32

#include "cache/marker_files.hpp"
#include "engine/core/handles.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <limits>

namespace ulsp::cache::detail {
namespace {

namespace fs = std::filesystem;
using Handle = core::Handle<void, ::CloseHandle>;
constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

[[noreturn]] void fail(std::string_view action, const fs::path& path, DWORD error) {
    marker_io_error(action, path, {static_cast<int>(error), std::system_category()});
}

void require_real_directory(HANDLE directory, const fs::path& path) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandle(directory, &info) == FALSE) {
        fail("cannot inspect marker directory", path, ::GetLastError());
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        fail("refusing a reparse point or non-directory at", path, ERROR_DIRECTORY);
    }
}

FILE_ID_INFO directory_id(HANDLE handle, const fs::path& path) {
    FILE_ID_INFO id{};
    if (::GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) == FALSE) {
        fail("cannot identify workspace root", path, ::GetLastError());
    }
    return id;
}

struct Opened {
    Handle file;
    DWORD error;
};

/// Windows' handle-relative open keeps both creates inside the pinned directory.
Opened open_relative(HANDLE directory, std::wstring& basename, ACCESS_MASK access,
                     ULONG disposition, ULONG options, DWORD sharing = share) {
    const auto bytes = static_cast<USHORT>(basename.size() * sizeof(wchar_t));
    UNICODE_STRING name{bytes, bytes, basename.data()};
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, directory, nullptr);
    IO_STATUS_BLOCK status{};
    HANDLE file = nullptr;
    const auto result = ::NtCreateFile(
        &file, access, &attributes, &status, nullptr, FILE_ATTRIBUTE_NORMAL, sharing, disposition,
        options | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    if (result < 0) {
        return {nullptr, ::RtlNtStatusToDosError(result)};
    }
    return {Handle(file), ERROR_SUCCESS};
}

class MarkerTemp {
public:
    MarkerTemp(HANDLE directory, const fs::path& path, const MarkerHooks& hooks)
        : directory_(directory), path_(path), hooks_(hooks) {
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            auto name = fs::path(marker_temp_name(path_, hooks_)).wstring();
            auto opened = open_relative(directory_, name, FILE_WRITE_DATA | DELETE | SYNCHRONIZE,
                                        FILE_CREATE, FILE_NON_DIRECTORY_FILE, FILE_SHARE_READ);
            if (opened.file) {
                file_ = std::move(opened.file);
                name_ = std::move(name);
                return;
            }
            if (opened.error != ERROR_FILE_EXISTS && opened.error != ERROR_ALREADY_EXISTS) {
                fail("cannot create marker temporary file for", path_, opened.error);
            }
        }
        fail("no available marker temporary file for", path_, ERROR_FILE_EXISTS);
    }

    ~MarkerTemp() {
        if (!published_) {
            FILE_DISPOSITION_INFO remove{TRUE};
            (void)::SetFileInformationByHandle(file_.get(), FileDispositionInfo, &remove,
                                               sizeof(remove));
        }
    }

    MarkerTemp(const MarkerTemp&) = delete;
    MarkerTemp& operator=(const MarkerTemp&) = delete;
    MarkerTemp(MarkerTemp&&) = delete;
    MarkerTemp& operator=(MarkerTemp&&) = delete;

    void publish(std::wstring_view name, std::string_view data) {
        if (hooks_.staged) {
            hooks_.staged(path_.parent_path() / name_);
        }
        while (!data.empty()) {
            const auto size = static_cast<DWORD>(
                std::min(data.size(), static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
            DWORD written = 0;
            if (::WriteFile(file_.get(), data.data(), size, &written, nullptr) == FALSE) {
                fail("cannot write", path_, ::GetLastError());
            }
            if (written == 0) {
                fail("cannot write", path_, ERROR_WRITE_FAULT);
            }
            data.remove_prefix(written);
        }
        if (::FlushFileBuffers(file_.get()) == FALSE) {
            fail("cannot sync", path_, ::GetLastError());
        }

        struct RenameInfo {
            BOOLEAN replace;
            HANDLE directory;
            DWORD bytes;
            std::array<wchar_t, std::size(L"index.json")> basename;
        };

        static_assert(offsetof(RenameInfo, basename) == offsetof(FILE_RENAME_INFO, FileName));
        RenameInfo rename{TRUE, directory_, static_cast<DWORD>(name.size() * sizeof(wchar_t)), {}};
        std::ranges::copy(name, rename.basename.begin());
        // FileRenameInformation is class 10 in the native ABI. Resolve the
        // native entry by name for builds against the public Windows SDK.
        using NtSetFile = NTSTATUS(NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
        const auto set_file = std::bit_cast<NtSetFile>(
            ::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile"));
        if (set_file == nullptr) {
            fail("cannot resolve native marker rename for", path_, ::GetLastError());
        }
        constexpr ULONG rename_information = 10;
        IO_STATUS_BLOCK io{};
        const auto status = set_file(file_.get(), &io, &rename, sizeof(rename), rename_information);
        if (status < 0) {
            fail("cannot publish", path_, ::RtlNtStatusToDosError(status));
        }
        published_ = true;
    }

private:
    HANDLE directory_;
    fs::path path_;
    const MarkerHooks& hooks_;
    std::wstring name_;
    Handle file_;
    bool published_ = false;
};

} // namespace

void write_marker_files(const fs::path& root, std::string_view json, const MarkerHooks& hooks,
                        std::string_view) {
    const auto path = root / ".ulsp";
    constexpr DWORD root_access = FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE;
    constexpr DWORD root_flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    const HANDLE raw = ::CreateFileW(root.c_str(), root_access, share, nullptr, OPEN_EXISTING,
                                     root_flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE) {
        fail("cannot open workspace root", root, ::GetLastError());
    }
    const Handle checkout(raw);
    require_real_directory(checkout.get(), root);
    std::wstring folder = L".ulsp";
    constexpr ACCESS_MASK directory_access =
        FILE_READ_ATTRIBUTES | FILE_ADD_FILE | FILE_TRAVERSE | SYNCHRONIZE;
    auto directory =
        open_relative(checkout.get(), folder, directory_access, FILE_OPEN, FILE_DIRECTORY_FILE);
    if (!directory.file &&
        (directory.error == ERROR_FILE_NOT_FOUND || directory.error == ERROR_PATH_NOT_FOUND)) {
        const HANDLE create = ::CreateFileW(root.c_str(), root_access | FILE_ADD_SUBDIRECTORY,
                                            share, nullptr, OPEN_EXISTING, root_flags, nullptr);
        if (create == INVALID_HANDLE_VALUE) {
            fail("cannot reopen workspace root to create", path, ::GetLastError());
        }
        const Handle writable_checkout(create);
        require_real_directory(writable_checkout.get(), root);
        const auto original = directory_id(checkout.get(), root);
        const auto current = directory_id(writable_checkout.get(), root);
        if (original.VolumeSerialNumber != current.VolumeSerialNumber ||
            !std::ranges::equal(original.FileId.Identifier, current.FileId.Identifier)) {
            fail("workspace root changed while opening", root, ERROR_DIRECTORY);
        }
        directory = open_relative(writable_checkout.get(), folder, directory_access, FILE_OPEN_IF,
                                  FILE_DIRECTORY_FILE);
    }
    if (!directory.file) {
        fail("cannot open marker directory", path, directory.error);
    }
    require_real_directory(directory.file.get(), path);
    MarkerTemp(directory.file.get(), path / ".gitignore", hooks).publish(L".gitignore", "*\n");
    MarkerTemp(directory.file.get(), path / "index.json", hooks).publish(L"index.json", json);
}

} // namespace ulsp::cache::detail

#endif
