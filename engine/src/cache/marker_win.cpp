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

struct Opened {
    Handle file;
    DWORD error;
};

/// Windows' handle-relative open keeps both creates inside the pinned directory.
Opened open_relative(HANDLE directory, std::wstring& basename, ACCESS_MASK access,
                     ULONG disposition, ULONG options) {
    const auto bytes = static_cast<USHORT>(basename.size() * sizeof(wchar_t));
    UNICODE_STRING name{bytes, bytes, basename.data()};
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, directory, nullptr);
    IO_STATUS_BLOCK status{};
    HANDLE file = nullptr;
    const auto result = ::NtCreateFile(
        &file, access, &attributes, &status, nullptr, FILE_ATTRIBUTE_NORMAL, share, disposition,
        options | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    if (result < 0) {
        return {nullptr, ::RtlNtStatusToDosError(result)};
    }
    return {Handle(file), ERROR_SUCCESS};
}

class MarkerTemp {
public:
    MarkerTemp(HANDLE directory, const fs::path& path) : directory_(directory), path_(path) {
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            auto name = fs::path(marker_temp_name(::GetCurrentProcessId())).wstring();
            auto opened = open_relative(directory_, name, FILE_WRITE_DATA | DELETE | SYNCHRONIZE,
                                        FILE_CREATE, FILE_NON_DIRECTORY_FILE);
            if (opened.file) {
                file_ = std::move(opened.file);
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
    Handle file_;
    bool published_ = false;
};

} // namespace

void write_marker_files(const std::filesystem::path& root, std::string_view json) {
    const auto path = root / ".ulsp";
    const HANDLE raw = ::CreateFileW(
        root.c_str(), FILE_READ_ATTRIBUTES | FILE_ADD_SUBDIRECTORY | FILE_TRAVERSE | SYNCHRONIZE,
        share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (raw == INVALID_HANDLE_VALUE) {
        fail("cannot open workspace root", root, ::GetLastError());
    }
    const Handle checkout(raw);
    require_real_directory(checkout.get(), root);
    std::wstring folder = L".ulsp";
    const auto directory = open_relative(
        checkout.get(), folder, FILE_READ_ATTRIBUTES | FILE_ADD_FILE | FILE_TRAVERSE | SYNCHRONIZE,
        FILE_OPEN_IF, FILE_DIRECTORY_FILE);
    if (!directory.file) {
        fail("cannot open marker directory", path, directory.error);
    }
    require_real_directory(directory.file.get(), path);
    MarkerTemp(directory.file.get(), path / ".gitignore").publish(L".gitignore", "*\n");
    MarkerTemp(directory.file.get(), path / "index.json").publish(L"index.json", json);
}

} // namespace ulsp::cache::detail

#endif
