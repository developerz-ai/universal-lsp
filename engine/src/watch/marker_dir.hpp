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
#include <memory>
#include <string>
#include <string_view>

namespace ulsp::watch {

class MarkerDir {
public:
    /// Makes it in `parent`. Throws IoError when it cannot, when what it opened is not a
    /// directory only this account can use, or when another account could put one in its
    /// place, here or in any directory above, by its mode or by an access control list: an event
    /// names a path, and a forged one would pass for the marker.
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

    /// Whether `absolute` is this directory or lies beneath it.
    bool holds(std::string_view absolute) const noexcept;

    /// The marker whose path `absolute` is; 0 for any other path.
    std::uint64_t number(std::string_view absolute) const noexcept;

    /// Creates marker `number` (> 0). False when the directory is no longer at its path, so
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

/// One in `parent`; null when it has no room for one: a watcher then looks at the
/// disk where it would have waited for a marker.
std::unique_ptr<MarkerDir> marker_dir_in(const std::filesystem::path& parent);

} // namespace ulsp::watch

#endif // ULSP_ENGINE_SRC_WATCH_MARKER_DIR_HPP
