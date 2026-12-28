// Windows listing: the query FindFirstFileExW makes, asked of the directory's
// handle, so one call returns names, attributes, sizes and times — no per-file
// stat. The times include the one WIN32_FIND_DATA leaves out, the change time:
// a file moved over another shows in nothing else, and no file is opened to
// know. Reparse points (symlinks, junctions) are never followed.
// Compiled only on _WIN32 (engine/CMakeLists.txt); the guard leaves an empty
// unit for CI's clang-tidy, which lists every tracked source on Linux.
#if defined(_WIN32)
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"
#include "engine/workspace/defaults.hpp"
#include "workspace/dir_reader.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::workspace::detail {
namespace {

constexpr DWORD share_all = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

core::IoError io_error(const std::string& what, const std::string& path, DWORD err) {
    return core::IoError("workspace::walk",
                         what + " '" + path +
                             "': " + std::system_category().message(static_cast<int>(err)),
                         "check permissions; the entry is skipped and reported, never fatal");
}

EntryKind kind_of(DWORD attributes) {
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return EntryKind::symlink;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return EntryKind::directory;
    }
    return (attributes & FILE_ATTRIBUTE_DEVICE) != 0 ? EntryKind::other : EntryKind::file;
}

/// Of what has them under these names: FILE_BASIC_INFO, FILE_FULL_DIR_INFO.
template <class Times>
FileStat file_stat(LARGE_INTEGER size, const Times& times) {
    return {static_cast<std::uint64_t>(size.QuadPart), unix_ns(times.LastWriteTime.QuadPart), 0,
            unix_ns(times.ChangeTime.QuadPart)};
}

} // namespace

core::Result<std::optional<PathInfo>> stat_path(const std::filesystem::path& path) {
    const core::WinHandle file = core::own_handle(
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, share_all, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    if (!file || !GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof(basic)) ||
        !GetFileInformationByHandleEx(file.get(), FileStandardInfo, &standard, sizeof(standard))) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ||
            err == ERROR_INVALID_NAME) { // `*.c`: no file is called so
            return std::optional<PathInfo>();
        }
        return core::fail(io_error("cannot stat", path.string(), err));
    }
    return std::optional<PathInfo>(
        PathInfo{kind_of(basic.FileAttributes), file_stat(standard.EndOfFile, basic)});
}

core::Result<std::optional<PathInfo>> stat_in(const RootHandle& root, const std::string& rel) {
    return stat_path(root.path / core::path_from_utf8(rel));
}

struct DirReader::State {
    core::WinHandle handle;
    alignas(FILE_FULL_DIR_INFO) std::array<std::byte, 65536> buffer{};
    const FILE_FULL_DIR_INFO* entry = nullptr; // what `next` returned last, in `buffer`
    std::filesystem::path dir;
    std::string rel;
};

core::Result<RootHandle> RootHandle::open(const std::filesystem::path& root) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        return core::fail(
            io_error("cannot open workspace root", root.string(), ERROR_PATH_NOT_FOUND));
    }
    RootHandle handle;
    handle.path = root;
    return handle;
}

DirReader::DirReader(std::unique_ptr<State> state) : state_(std::move(state)) {}

DirReader::~DirReader() = default;

DirReader::DirReader(DirReader&& other) noexcept = default;

core::Result<DirReader> DirReader::open(const RootHandle& root, const std::string& rel) {
    auto state = std::make_unique<State>();
    state->dir = rel.empty() ? root.path : root.path / core::path_from_utf8(rel);
    state->rel = rel;
    state->handle =
        core::own_handle(CreateFileW(state->dir.c_str(), FILE_LIST_DIRECTORY, share_all, nullptr,
                                     OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!state->handle) {
        return core::fail(io_error("cannot list directory", rel, GetLastError()));
    }
    return DirReader(std::move(state));
}

core::Result<std::optional<std::string>> DirReader::read_gitignore() {
    const std::filesystem::path file = state_->dir / L".gitignore";
    const DWORD attrs = GetFileAttributesW(file.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return std::optional<std::string>();
        }
        return core::fail(io_error("cannot stat", file.string(), err));
    }
    if (kind_of(attrs) != EntryKind::file) {
        return std::optional<std::string>();
    }
    const auto source = core::MappedFile::read_source_beneath(state_->dir, L".gitignore",
                                                              {.max_bytes = max_index_bytes});
    if (!source) {
        // A refusal is a problem of this file, not the end of the walk.
        return core::fail(source.error());
    }
    return std::optional<std::string>(std::in_place, source.value().view());
}

core::Result<std::optional<DirEntry>> DirReader::next() {
    auto& [handle, buffer, entry, dir, rel] = *state_;
    for (;;) {
        if (entry != nullptr && entry->NextEntryOffset != 0) {
            entry = reinterpret_cast<const FILE_FULL_DIR_INFO*>(
                reinterpret_cast<const std::byte*>(entry) + entry->NextEntryOffset);
        } else if (GetFileInformationByHandleEx(handle.get(), FileFullDirectoryInfo, buffer.data(),
                                                static_cast<DWORD>(buffer.size()))) {
            entry = reinterpret_cast<const FILE_FULL_DIR_INFO*>(buffer.data());
        } else {
            const DWORD err = GetLastError();
            // The second is of the root of an empty volume, which has no "." either.
            if (err == ERROR_NO_MORE_FILES || err == ERROR_FILE_NOT_FOUND) {
                return std::optional<DirEntry>();
            }
            return core::fail(io_error("cannot list directory", rel, err));
        }
        const std::wstring_view name(entry->FileName, entry->FileNameLength / sizeof(wchar_t));
        if (name != L"." && name != L"..") {
            return std::optional<DirEntry>(DirEntry{core::utf8::from_utf16(name),
                                                    kind_of(entry->FileAttributes),
                                                    !core::utf8::valid_utf16(name)});
        }
    }
}

core::Result<std::optional<FileStat>> DirReader::stat(const DirEntry& /*entry*/) {
    // The entry `next` just returned already holds it.
    return std::optional<FileStat>(file_stat(state_->entry->EndOfFile, *state_->entry));
}

} // namespace ulsp::workspace::detail

#endif // defined(_WIN32)
