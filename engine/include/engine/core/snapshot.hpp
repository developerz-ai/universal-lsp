// Published immutable state. The committer builds a new `T`, publishes it; a
// reader acquires once per request and keeps that version for the whole
// request — no lock held, no torn read across two versions (spec §6.4).
//
// This is the one sanctioned use of `std::shared_ptr` in the engine: a snapshot
// is genuinely shared between the committer and every in-flight reader.
#ifndef ULSP_ENGINE_CORE_SNAPSHOT_HPP
#define ULSP_ENGINE_CORE_SNAPSHOT_HPP

#include "engine/core/error.hpp"

#include <atomic>
#include <memory>
#include <utility>
#include <version>

#if !defined(__cpp_lib_atomic_shared_ptr)
#include <mutex>
#endif

namespace ulsp::core {

template <class T>
class Published {
public:
    explicit Published(std::shared_ptr<const T> initial) { publish(std::move(initial)); }

    /// The current version. Hold it for the whole request; acquire once.
    std::shared_ptr<const T> acquire() const noexcept {
#if defined(__cpp_lib_atomic_shared_ptr)
        return current_.load(std::memory_order_acquire);
#else
        const std::scoped_lock lock(mutex_);
        return current_;
#endif
    }

    /// Replaces the current version. Readers holding the old one keep it alive
    /// until they finish. Null is an `InvariantError`: "no snapshot" is not a version.
    void publish(std::shared_ptr<const T> next) {
        if (next == nullptr) {
            throw InvariantError("core::Published::publish", "published a null snapshot",
                                 "build the new version before publishing; there is no "
                                 "'empty' version, publish an empty T instead");
        }
#if defined(__cpp_lib_atomic_shared_ptr)
        current_.store(std::move(next), std::memory_order_release);
#else
        {
            // Swap, then let `next` (now the old version) die after unlocking:
            // the last reference's deleter may itself call `acquire()`.
            const std::scoped_lock lock(mutex_);
            current_.swap(next);
        }
#endif
    }

private:
#if defined(__cpp_lib_atomic_shared_ptr)
    std::atomic<std::shared_ptr<const T>> current_;
#else
    // Standard library without P0718 (libstdc++ < 12, libc++ to date): the
    // same contract behind a mutex. Readers serialise only for the refcount
    // bump, never for the duration of the request.
    mutable std::mutex mutex_;
    std::shared_ptr<const T> current_;
#endif
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_SNAPSHOT_HPP
