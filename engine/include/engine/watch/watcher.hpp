// The kernel's change feed, behind one interface with three real
// implementations: inotify (Linux), FSEvents (macOS), ReadDirectoryChangesW
// (Windows). Events say WHERE something may have changed, never what: the
// workspace stats and hashes to find out (workspace/file_table.hpp).
//
// Lost events are never silent. inotify queue overflow, FSEvents
// MustScanSubDirs and ERROR_NOTIFY_ENUM_DIR surface as `subtree` events (or
// `overflow` for the whole tree); the workspace rescans and reports
// `watch = degraded`. A watch limit hit (`add_directory` → limit_reached) is
// degraded too, with a periodic rescan standing in for the missing watches.
//
// No thread of its own: the owner calls `poll` from its loop.
#ifndef ULSP_ENGINE_WATCH_WATCHER_HPP
#define ULSP_ENGINE_WATCH_WATCHER_HPP

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::watch {

struct WatchEvent {
    enum class Kind : std::uint8_t {
        path,     // this entry may have changed
        subtree,  // rescan this directory (trailing '/') and below
        overflow, // events were lost: rescan everything
    };

    Kind kind = Kind::path;
    std::string path; // workspace-relative, '/'-separated
    /// A `subtree` the backend reports because it LOST events below it
    /// (FSEvents MustScanSubDirs), not because a directory appeared: rescanned
    /// the same, and reported as degraded like an overflow.
    bool lost = false;
};

enum class AddResult : std::uint8_t { ok, limit_reached };

class Watcher {
public:
    Watcher() = default;
    virtual ~Watcher() = default;
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;
    Watcher(Watcher&&) = delete;
    Watcher& operator=(Watcher&&) = delete;

    /// Starts watching one directory (workspace-relative, trailing '/', "" =
    /// root). Recursive backends watch the whole tree from construction and
    /// return ok. A directory that vanished meanwhile is not an error.
    virtual AddResult add_directory(std::string_view dir) = 0;

    /// Appends the events that arrive within `timeout` (zero: only those
    /// already queued). Returns early once any event arrived.
    virtual void poll(std::chrono::milliseconds timeout, std::vector<WatchEvent>& out) = 0;

    /// Delivers everything the backend still buffers for changes made before
    /// this call (FSEvents delivers late: it waits for a marker of its own, and
    /// reports the root as a `subtree` when that does not come); a no-op where events are
    /// queued synchronously by the writing syscall (inotify).
    virtual void flush() {}
};

/// The platform's backend for `root`. Throws `IoError` when the kernel
/// refuses to start one (e.g. the per-user inotify instance limit).
std::unique_ptr<Watcher> make_native_watcher(const std::filesystem::path& root);

} // namespace ulsp::watch

#endif // ULSP_ENGINE_WATCH_WATCHER_HPP
