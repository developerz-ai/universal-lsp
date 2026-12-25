// One directory listing, per platform (dir_reader_posix.cpp, dir_reader_win.cpp).
// The walk's shared logic (walker.cpp) sees only this.
#ifndef ULSP_ENGINE_WORKSPACE_DIR_READER_HPP
#define ULSP_ENGINE_WORKSPACE_DIR_READER_HPP

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/workspace/walker.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace ulsp::workspace::detail {

enum class EntryKind : std::uint8_t { file, directory, symlink, other };

struct DirEntry {
    std::string name;
    EntryKind kind = EntryKind::other;
};

struct PathInfo {
    EntryKind kind = EntryKind::other;
    FileStat stat;
};

/// `lstat` of one path (symlinks not followed); nullopt when it does not exist.
/// On a case-insensitive volume a stale spelling is an absent path: a leaf whose
/// case differs from the name on disk also returns nullopt (a.c -> A.c).
core::Result<std::optional<PathInfo>> stat_path(const std::filesystem::path& path);

/// The open workspace root every listing is relative to.
struct RootHandle {
    std::filesystem::path path;
#if !defined(_WIN32)
    core::UniqueFd fd;
#endif

    static core::Result<RootHandle> open(const std::filesystem::path& root);
};

/// `stat_path` of the workspace-relative `rel`: what a walk that comes by there gets of it.
/// It applies the same case check as `stat_path` to the final leaf of `rel`.
core::Result<std::optional<PathInfo>> stat_in(const RootHandle& root, const std::string& rel);

class DirReader {
public:
    /// `rel` is workspace-relative with a trailing '/' ("" for the root).
    static core::Result<DirReader> open(const RootHandle& root, const std::string& rel);

    ~DirReader();
    DirReader(DirReader&& other) noexcept;
    DirReader& operator=(DirReader&&) = delete;
    DirReader(const DirReader&) = delete;
    DirReader& operator=(const DirReader&) = delete;

    /// This directory's `.gitignore`; nullopt when absent (or a symlink, which
    /// git does not follow either).
    core::Result<std::optional<std::string>> read_gitignore();

    /// The next entry, "." and ".." skipped; nullopt at the end.
    core::Result<std::optional<DirEntry>> next();

    /// `stat` of the entry `next` returned LAST (Windows answers from that
    /// entry's find data); nullopt when it vanished meanwhile.
    core::Result<std::optional<FileStat>> stat(const DirEntry& entry);

private:
    struct State;
    explicit DirReader(std::unique_ptr<State> state);

    std::unique_ptr<State> state_;
};

} // namespace ulsp::workspace::detail

#endif // ULSP_ENGINE_WORKSPACE_DIR_READER_HPP
