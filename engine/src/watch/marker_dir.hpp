// The private directory where a watcher writes the markers it waits for
// (docs/engine/filesystem-changes.md). It lives in TMPDIR, which other accounts may
// share and cleaners empty: once the directory made here is gone, its name may lead
// anywhere. So a marker is created beneath the descriptor opened at the start, never
// over something that exists, and the directory is never made a second time.
#ifndef ULSP_ENGINE_SRC_WATCH_MARKER_DIR_HPP
#define ULSP_ENGINE_SRC_WATCH_MARKER_DIR_HPP

#include "engine/core/handles.hpp"

#include <sys/types.h>

#include <cstdint>
#include <filesystem>
#include <string>

namespace ulsp::watch {

class MarkerDir {
public:
    /// Makes it in `parent`. Throws IoError when it cannot, or when what it opened is
    /// not a directory only this account can use.
    explicit MarkerDir(const std::filesystem::path& parent);
    /// Removes it if it is still the one at its path, and empty.
    ~MarkerDir();
    MarkerDir(const MarkerDir&) = delete;
    MarkerDir& operator=(const MarkerDir&) = delete;
    MarkerDir(MarkerDir&&) = delete;
    MarkerDir& operator=(MarkerDir&&) = delete;

    /// Canonical, as the events name it.
    const std::string& path() const noexcept { return path_; }

    /// The volume it is on.
    dev_t volume() const noexcept { return volume_; }

    /// Creates marker `number`. False when the directory is no longer at its path, so
    /// no event would come, or when that name exists already.
    bool put(std::uint64_t number) const noexcept;

    /// Removes a marker `put` created.
    void remove(std::uint64_t number) const noexcept;

private:
    bool in_place() const noexcept;

    std::string path_;
    core::UniqueFd dir_;
    dev_t volume_ = 0;
    ino_t inode_ = 0;
};

} // namespace ulsp::watch

#endif // ULSP_ENGINE_SRC_WATCH_MARKER_DIR_HPP
