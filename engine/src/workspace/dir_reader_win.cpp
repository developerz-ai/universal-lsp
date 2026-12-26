// Windows listing: FindFirstFileExW with the basic info level and large
// fetches, so one call returns names, attributes, sizes and write times — no
// per-file stat. Reparse points (symlinks, junctions) are never followed.
// Compiled only on _WIN32 (engine/CMakeLists.txt); the guard leaves an empty
// unit for CI's clang-tidy, which lists every tracked source on Linux.
#if defined(_WIN32)
#include "engine/core/path_encoding.hpp"
#include "workspace/dir_reader.hpp"
#include "workspace/read_text.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::workspace::detail {
namespace {

// 100 ns ticks between 1601-01-01 (FILETIME) and 1970-01-01 (Unix).
constexpr std::int64_t epoch_delta_ticks = 116'444'736'000'000'000;

namespace fs = std::filesystem;

// A search handle is not a kernel object: core::WinSearchHandle owns one with
// FindClose (engine/core/handles.hpp), so none leaks on an early return.
using FindHandle = core::WinSearchHandle;

core::IoError io_error(const std::string& what, const std::string& path, DWORD err) {
    return core::IoError("workspace::walk",
                         what + " '" + path +
                             "': " + std::system_category().message(static_cast<int>(err)),
                         "check permissions; the entry is skipped and reported, never fatal");
}

std::int64_t unix_ns(FILETIME t) {
    const auto ticks = static_cast<std::int64_t>(
        (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime);
    return (ticks - epoch_delta_ticks) * 100;
}

bool literal_path(const fs::path& path) {
    // The '?' in an extended-length prefix is not a wildcard.
    const std::wstring& text = path.native();
    const std::wstring_view body =
        text.starts_with(L"\\\\?\\") ? std::wstring_view(text).substr(4) : text;
    return body.find_first_of(L"*?") == std::wstring_view::npos &&
           body.find(L'\0') == std::wstring_view::npos;
}

PathInfo path_info(const WIN32_FIND_DATAW& data) {
    PathInfo info;
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        info.kind = EntryKind::symlink;
    } else if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        info.kind = EntryKind::directory;
    } else {
        info.kind = EntryKind::file;
    }
    info.stat = FileStat{(static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow,
                         unix_ns(data.ftLastWriteTime), 0};
    return info;
}

// FindFirstFileExW resolves a stale spelling and reports the name as stored on
// disk. Check each component of `key` (relative to the workspace) against the
// spelling its parent stores: a case-only rename of a directory or a file
// leaves the old key resolving. `root` is the caller-named directory: neither
// it nor anything above it is an index key, and the user may spell it any way.
core::Result<std::optional<WIN32_FIND_DATAW>> find_exact(const fs::path& root,
                                                         const fs::path& key) {
    fs::path prefix = root;
    WIN32_FIND_DATAW found{};
    for (const auto& part : key) {
        const std::wstring name = part.wstring();
        if (name.empty() || name == L"." || name == L"..") {
            continue;
        }
        const std::wstring query = (prefix / name).wstring();
        const HANDLE raw =
            ::FindFirstFileExW(query.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch,
                               nullptr, FIND_FIRST_EX_LARGE_FETCH);
        FindHandle find(raw == INVALID_HANDLE_VALUE ? nullptr : raw);
        if (!find) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
                return std::optional<WIN32_FIND_DATAW>();
            }
            return core::fail(io_error("cannot stat", prefix.string(), err));
        }
        if (name != std::wstring_view(found.cFileName)) {
            return std::optional<WIN32_FIND_DATAW>();
        }
        prefix /= found.cFileName;
    }
    return std::optional<WIN32_FIND_DATAW>(found);
}

} // namespace

core::Result<std::optional<PathInfo>> stat_path(const std::filesystem::path& path) {
    if (!literal_path(path)) {
        return std::optional<PathInfo>();
    }
    // `stat_path` takes a path as the caller spelled it, often absolute (the
    // Git index, .gitignore). No component's case is an index key there. Callers
    // with a workspace-relative key use `stat_in`, which anchors at the root.
    WIN32_FIND_DATAW data{};
    const HANDLE raw =
        ::FindFirstFileExW(path.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                           FIND_FIRST_EX_LARGE_FETCH);
    FindHandle find(raw == INVALID_HANDLE_VALUE ? nullptr : raw);
    if (!find) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return std::optional<PathInfo>();
        }
        return core::fail(io_error("cannot stat", path.string(), err));
    }
    return std::optional<PathInfo>(path_info(data));
}

core::Result<std::optional<PathInfo>> stat_in(const RootHandle& root, const std::string& rel) {
    const fs::path key = core::path_from_utf8(rel);
    if (!literal_path(root.path / key)) {
        return std::optional<PathInfo>();
    }
    // Index keys are relative names, not roots or navigation components.
    if (key.empty() || key.has_root_path()) {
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
    // The final name query already carries all stat fields. Do not search the leaf twice.
    return std::optional<PathInfo>(path_info(*current.value()));
}

struct DirReader::State {
    HANDLE find = INVALID_HANDLE_VALUE;
    WIN32_FIND_DATAW data{};
    bool have_pending = true; // FindFirstFileExW already returned the first entry
    std::filesystem::path dir;
    std::string rel;

    ~State() {
        if (find != INVALID_HANDLE_VALUE) {
            FindClose(find);
        }
    }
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
    const std::wstring pattern = (state->dir / L"*").wstring();
    state->find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &state->data,
                                   FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (state->find == INVALID_HANDLE_VALUE) {
        return core::fail(io_error("cannot list directory", rel, GetLastError()));
    }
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
    for (;;) {
        if (!state_->have_pending) {
            if (!FindNextFileW(state_->find, &state_->data)) {
                const DWORD err = GetLastError();
                if (err == ERROR_NO_MORE_FILES) {
                    return std::optional<DirEntry>();
                }
                return core::fail(io_error("cannot list directory", state_->rel, err));
            }
        }
        state_->have_pending = false;
        const std::wstring_view name(state_->data.cFileName);
        if (name == L"." || name == L"..") {
            continue;
        }
        const DWORD attrs = state_->data.dwFileAttributes;
        DirEntry entry{core::path_to_utf8(state_->data.cFileName), EntryKind::file};
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            entry.kind = EntryKind::symlink;
        } else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            entry.kind = EntryKind::directory;
        } else if ((attrs & FILE_ATTRIBUTE_DEVICE) != 0) {
            entry.kind = EntryKind::other;
        }
        return std::optional<DirEntry>(std::move(entry));
    }
}

core::Result<std::optional<FileStat>> DirReader::stat(const DirEntry& /*entry*/) {
    // The find data of the entry `next` just returned already holds it.
    const WIN32_FIND_DATAW& d = state_->data;
    const std::uint64_t size = (static_cast<std::uint64_t>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
    return std::optional<FileStat>(FileStat{size, unix_ns(d.ftLastWriteTime), 0});
}

} // namespace ulsp::workspace::detail

#endif // defined(_WIN32)
