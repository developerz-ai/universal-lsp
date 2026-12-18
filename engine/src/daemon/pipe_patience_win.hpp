// How long a client's pipe operation may wait (socket.hpp, limit_waits). Private
// to engine/src/daemon/socket_win.cpp.
#ifndef ULSP_ENGINE_SRC_DAEMON_PIPE_PATIENCE_WIN_HPP
#define ULSP_ENGINE_SRC_DAEMON_PIPE_PATIENCE_WIN_HPP

#if defined(_WIN32)
#include "daemon/socket.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace ulsp::daemon {

/// The patience `limit_waits` set per handle, in milliseconds; a handle without
/// one waits as long as it takes. Forgotten when the handle closes, before its
/// value can name another.
class Patience {
public:
    void set(NativeHandle handle, DWORD ms) {
        const std::scoped_lock lock(mutex_);
        std::erase_if(limits_, [&](const auto& limit) { return limit.first == handle; });
        limits_.emplace_back(handle, ms);
    }

    DWORD of(NativeHandle handle) {
        const std::scoped_lock lock(mutex_);
        const auto it = std::ranges::find(limits_, handle, &std::pair<NativeHandle, DWORD>::first);
        return it == limits_.end() ? INFINITE : it->second;
    }

    void forget(NativeHandle handle) {
        const std::scoped_lock lock(mutex_);
        std::erase_if(limits_, [&](const auto& limit) { return limit.first == handle; });
    }

private:
    std::mutex mutex_;
    std::vector<std::pair<NativeHandle, DWORD>> limits_; // a few clients' handles at most
};

inline Patience& patience() {
    static Patience instance;
    return instance;
}

} // namespace ulsp::daemon

#endif // defined(_WIN32)

#endif // ULSP_ENGINE_SRC_DAEMON_PIPE_PATIENCE_WIN_HPP
