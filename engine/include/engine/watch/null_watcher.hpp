// A watcher that reports nothing: for batch CLI verbs, which live for one
// command and learn about the disk from their opening walk alone. Watching
// every directory just to exit is the cost this avoids (inotify setup is
// O(directories)).
#ifndef ULSP_ENGINE_WATCH_NULL_WATCHER_HPP
#define ULSP_ENGINE_WATCH_NULL_WATCHER_HPP

#include "engine/watch/watcher.hpp"

namespace ulsp::watch {

class NullWatcher final : public Watcher {
public:
    AddResult add_directory(std::string_view /*dir*/) override { return AddResult::ok; }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<WatchEvent>& /*out*/) override {}
};

} // namespace ulsp::watch

#endif // ULSP_ENGINE_WATCH_NULL_WATCHER_HPP
