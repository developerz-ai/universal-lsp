// Windows listing: buffered FileIdExtdDirectoryInfo carries names, metadata and
// full file identities without opening individual files. Reparse points are not followed.
// Compiled only on _WIN32; the guard leaves an empty unit for Linux clang-tidy.
#if defined(_WIN32)
#include "engine/core/path_encoding.hpp"
#include "workspace/dir_reader.hpp"
#include "workspace/read_text.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::workspace::detail {
namespace {

// 100 ns ticks between 1601-01-01 and 1970-01-01.
constexpr std::int64_t epoch_delta_ticks = 116'444'736'000'000'000;
namespace fs = std::filesystem;
constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr DWORD open_flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;

core::IoError io_error(const std::string& what, const std::string& path, DWORD err) {
    return core::IoError("workspace::walk",
                         what + " '" + path +
                             "': " + std::system_category().message(static_cast<int>(err)),
                         "check permissions; the entry is skipped and reported, never fatal");
}

std::int64_t unix_ns(std::int64_t ticks) {
    return (ticks - epoch_delta_ticks) * 100;
}

// FNV-1a over the volume in little-endian order and every byte of the file ID.
// Enumeration and exact lookup must use the same normalization, not just the
// low 64 bits (ReFS identities use all 128). This is a fingerprint, not an ABI ID.
std::uint64_t identity(ULONGLONG volume, const FILE_ID_128& id) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned shift = 0; shift < 64; shift += 8) {
        hash = (hash ^ ((volume >> shift) & 0xffU)) * 1099511628211ULL;
    }
    for (const auto byte : id.Identifier) {
        hash = (hash ^ byte) * 1099511628211ULL;
    }
    return hash;
}

FileStat file_stat(LARGE_INTEGER size, LARGE_INTEGER write_time, ULONGLONG volume,
                   const FILE_ID_128& id) {
    return FileStat{static_cast<std::uint64_t>(size.QuadPart), unix_ns(write_time.QuadPart),
                    identity(volume, id)};
}

fs::path directory_open_path(const fs::path& path) {
    // A walk key ends in '/', but CreateFileW needs the directory name itself.
    constexpr std::wstring_view separators = L"\\/";
    const std::wstring_view text = path.native();
    const auto last = text.find_last_not_of(separators);
    if (last == std::wstring_view::npos || last + 1 == text.size() || text[last] == L':') {
        return path; // includes drive roots; C: and C:\ name different directories
    }
    const auto trimmed = text.substr(0, last + 1);
    const auto first = trimmed.find_first_not_of(separators);
    if (first >= 2) {
        // A UNC share is not part of path::root_name(). Keep its root separator.
        auto unc = trimmed.substr(first);
        if (unc.starts_with(L"?\\") || unc.starts_with(L".\\")) {
            unc.remove_prefix(2);
            if (unc.size() < 4 ||
                ::CompareStringOrdinal(unc.data(), 4, L"UNC\\", 4, TRUE) != CSTR_EQUAL) {
                // Device/volume roots have a single component after the prefix.
                if (unc.find_first_of(separators) == std::wstring_view::npos) {
                    return path;
                }
                return fs::path(trimmed);
            }
            unc.remove_prefix(4);
        }
        const auto share_name = unc.find_first_not_of(separators, unc.find_first_of(separators));
        if (share_name == std::wstring_view::npos ||
            unc.find_first_of(separators, share_name) == std::wstring_view::npos) {
            return path;
        }
    }
    return fs::path(trimmed);
}

bool literal_path(const fs::path& path) {
    // The '?' in an extended-length prefix is not a wildcard.
    const std::wstring& text = path.native();
    const std::wstring_view body =
        text.starts_with(L"\\\\?\\") ? std::wstring_view(text).substr(4) : text;
    return body.find_first_of(L"*?") == std::wstring_view::npos &&
           body.find(L'\0') == std::wstring_view::npos;
}

EntryKind entry_kind(DWORD attributes) {
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return EntryKind::symlink;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return EntryKind::directory;
    }
    if ((attributes & FILE_ATTRIBUTE_DEVICE) != 0) {
        return EntryKind::other;
    }
    return EntryKind::file;
}

// FindFirstFileExW resolves a stale spelling and reports the name as stored on
// disk. Check each component below the caller-spelled root before opening the
// leaf. These search results are only spelling checks, never metadata to combine
// with a later handle's identity during a replacement.
core::Result<bool> find_exact(const fs::path& root, const fs::path& key) {
    fs::path prefix = root;
    for (auto part = key.begin(); part != key.end(); ++part) {
        const std::wstring name = part->wstring();
        const fs::path query = prefix / name;
        WIN32_FIND_DATAW found{};
        const HANDLE raw =
            ::FindFirstFileExW(query.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch,
                               nullptr, FIND_FIRST_EX_LARGE_FETCH);
        const core::WinSearchHandle find(raw == INVALID_HANDLE_VALUE ? nullptr : raw);
        if (!find) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
                return false;
            }
            return core::fail(io_error("cannot stat", core::path_text(query), err));
        }
        if (name != std::wstring_view(found.cFileName)) {
            return false;
        }
        auto next = part;
        ++next;
        if (next != key.end() && (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            return false;
        }
        prefix /= found.cFileName;
    }
    return true;
}

} // namespace

core::Result<std::optional<PathInfo>> stat_path(const std::filesystem::path& path) {
    if (!literal_path(path)) {
        return std::optional<PathInfo>();
    }
    // No spelling check: components above an index key belong to the caller.
    const auto file = core::own_handle(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, share,
                                                     nullptr, OPEN_EXISTING, open_flags, nullptr));
    if (!file) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return std::optional<PathInfo>();
        }
        return core::fail(io_error("cannot stat", core::path_text(path), err));
    }
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    FILE_ID_INFO id{};
    if (!::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof(basic)) ||
        !::GetFileInformationByHandleEx(file.get(), FileStandardInfo, &standard,
                                        sizeof(standard)) ||
        !::GetFileInformationByHandleEx(file.get(), FileIdInfo, &id, sizeof(id))) {
        const DWORD err = GetLastError();
        return core::fail(
            io_error("cannot read file metadata and identity", core::path_text(path), err));
    }
    return std::optional<PathInfo>(PathInfo{
        entry_kind(basic.FileAttributes),
        file_stat(standard.EndOfFile, basic.LastWriteTime, id.VolumeSerialNumber, id.FileId)});
}

core::Result<std::optional<PathInfo>> stat_in(const RootHandle& root, const std::string& rel) {
    const fs::path key = core::path_from_utf8(rel);
    if (!literal_path(root.path / key) || key.empty() || key.has_root_path()) {
        return std::optional<PathInfo>();
    }
    for (const auto& part : key) {
        if (part.empty() || part == L"." || part == L"..") {
            return std::optional<PathInfo>();
        }
    }
    const auto current = find_exact(root.path, key);
    if (!current) {
        return core::fail(current.error());
    }
    if (!current.value()) {
        return std::optional<PathInfo>();
    }
    return stat_path(root.path / key);
}

struct DirReader::State {
    core::WinHandle directory;
    alignas(FILE_ID_EXTD_DIR_INFO) std::array<std::byte, 64 * 1024> buffer{};
    std::size_t offset = 0;
    bool buffered = false;
    bool finished = false;
    FILE_INFO_BY_HANDLE_CLASS query = FileIdExtdDirectoryRestartInfo;
    ULONGLONG volume = 0;
    const FILE_ID_EXTD_DIR_INFO* current = nullptr;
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
    const auto path = rel.empty() ? root.path : root.path / core::path_from_utf8(rel);
    state->dir = directory_open_path(path);
    state->rel = rel;
    state->directory = core::own_handle(
        ::CreateFileW(state->dir.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, share,
                      nullptr, OPEN_EXISTING, open_flags, nullptr));
    if (!state->directory) {
        return core::fail(io_error("cannot list directory", rel, GetLastError()));
    }
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    FILE_ID_INFO id{};
    const HANDLE directory = state->directory.get();
    if (!::GetFileInformationByHandleEx(directory, FileAttributeTagInfo, &attributes,
                                        sizeof(attributes)) ||
        !::GetFileInformationByHandleEx(directory, FileIdInfo, &id, sizeof(id))) {
        return core::fail(io_error("cannot identify directory", rel, GetLastError()));
    }
    if (entry_kind(attributes.FileAttributes) != EntryKind::directory) {
        return core::fail(
            io_error("refusing reparse point or non-directory", rel, ERROR_DIRECTORY));
    }
    state->volume = id.VolumeSerialNumber;
    return DirReader(std::move(state));
}

core::Result<std::optional<std::string>> DirReader::read_gitignore() {
    const std::filesystem::path file = state_->dir / L".gitignore";
    const DWORD attrs = GetFileAttributesW(file.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return std::optional<std::string>();
    }
    try {
        return read_config_if_exists(file);
    } catch (const core::IoError& error) {
        // Too large, or not ours to read: a problem of this file, and no end of the walk.
        return core::fail(error);
    }
}

core::Result<std::optional<DirEntry>> DirReader::next() {
    state_->current = nullptr; // Advancing is the only operation that can refill the buffer.
    for (;;) {
        if (state_->finished) {
            return std::optional<DirEntry>();
        }
        if (!state_->buffered) {
            if (!::GetFileInformationByHandleEx(state_->directory.get(), state_->query,
                                                state_->buffer.data(),
                                                static_cast<DWORD>(state_->buffer.size()))) {
                const DWORD err = GetLastError();
                if (err == ERROR_NO_MORE_FILES) {
                    state_->finished = true;
                    return std::optional<DirEntry>();
                }
                return core::fail(io_error("cannot list directory identities", state_->rel, err));
            }
            state_->query = FileIdExtdDirectoryInfo;
            state_->offset = 0;
        }
        const auto& data =
            *reinterpret_cast<const FILE_ID_EXTD_DIR_INFO*>(state_->buffer.data() + state_->offset);
        state_->buffered = data.NextEntryOffset != 0;
        state_->offset += data.NextEntryOffset;
        const std::wstring_view name(data.FileName, data.FileNameLength / sizeof(wchar_t));
        if (name == L"." || name == L"..") {
            continue;
        }
        state_->current = &data;
        return std::optional<DirEntry>(
            DirEntry{core::path_to_utf8(fs::path(name)), entry_kind(data.FileAttributes)});
    }
}

core::Result<std::optional<FileStat>> DirReader::stat(const DirEntry& /*entry*/) {
    // Fingerprint only kept entries. The buffer still holds the exact record
    // next() returned, even if the path was replaced in the meantime.
    const auto* data = state_->current;
    if (data == nullptr) {
        return std::optional<FileStat>();
    }
    return std::optional<FileStat>(
        file_stat(data->EndOfFile, data->LastWriteTime, state_->volume, data->FileId));
}

} // namespace ulsp::workspace::detail

#endif // defined(_WIN32)
