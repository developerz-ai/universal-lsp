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
/// The path may be absolute: no spelling is compared, because everything above
/// an index key was named by the caller and may use any case on a volume that
/// ignores it. Use `stat_in` for a workspace-relative key.
/// Windows reads metadata and FileIdInfo from one no-follow file handle; an
/// identity query failure is an error, never successful metadata with inode 0.
core::Result<std::optional<PathInfo>> stat_path(const std::filesystem::path& path);

/// The open workspace root every listing is relative to.
struct RootHandle {
    std::filesystem::path path;
#if !defined(_WIN32)
    core::UniqueFd fd;
#endif

    static core::Result<RootHandle> open(const std::filesystem::path& root);
};

/// `stat_path` of the workspace-relative key `rel`: what a walk that comes by
/// there gets of it. On a case-insensitive volume each component below `root`
/// must use the spelling the volume stores, including a file's leaf: a stale
/// `a.c` after a case-only rename to `A.c` returns nullopt (and so does a stale
/// parent after `src` -> `Src`). The root's own spelling is the caller's.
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

    /// `stat` of the entry `next` returned LAST. POSIX can return nullopt if it vanished.
    /// Windows returns the stat from the buffered FileIdExtdDirectoryInfo record, including
    /// its volume-plus-full-file-ID fingerprint, even if the name has since vanished.
    core::Result<std::optional<FileStat>> stat(const DirEntry& entry);

private:
    struct State;
    explicit DirReader(std::unique_ptr<State> state);

    std::unique_ptr<State> state_;
};

} // namespace ulsp::workspace::detail

#endif // ULSP_ENGINE_WORKSPACE_DIR_READER_HPP
