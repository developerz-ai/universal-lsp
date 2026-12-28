// What the watcher of Linux knows its root by. It is given the look at the root, so that a test can
// change the disk between that and the watch: threads alone do not meet there each time.
#ifndef ULSP_ENGINE_SRC_WATCH_INOTIFY_HPP
#define ULSP_ENGINE_SRC_WATCH_INOTIFY_HPP

#include "engine/watch/watcher.hpp"

#include <sys/types.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace ulsp::watch {

using RootId = std::pair<dev_t, ino_t>;

/// What is at the path of the root.
struct RootPlace {
    std::optional<RootId> id; // of the directory there
    bool empty = false;       // no directory is there, and not only that nobody can say
};

RootPlace look_at_root(const std::filesystem::path& root);

using LookAtRoot = std::function<RootPlace(const std::filesystem::path& root)>;

/// make_native_watcher() passes look_at_root().
std::unique_ptr<Watcher> make_inotify_watcher(const std::filesystem::path& root, LookAtRoot look);

} // namespace ulsp::watch

#endif // ULSP_ENGINE_SRC_WATCH_INOTIFY_HPP
