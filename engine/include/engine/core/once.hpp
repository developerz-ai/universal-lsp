// `std::call_once` for a function that may throw.
//
// libstdc++ runs the function under the C library's pthread_once, so what it
// throws must unwind through that C frame. musl's has no unwind tables: there the
// exception finds no handler and ends the process, whoever was waiting to catch
// it. The published Linux binaries are static musl builds (docs/engine/releasing.md):
// one undecodable cache entry, or one cancelled LSP request, took the daemon and
// every other session with it. Guard: scripts/lint/no-call-once.ts.
//
// Same contract as std::call_once: one caller runs the function while the others
// wait; if it throws, that caller gets the exception and the next one tries again.
#ifndef ULSP_ENGINE_CORE_ONCE_HPP
#define ULSP_ENGINE_CORE_ONCE_HPP

#include <atomic>
#include <utility>

namespace ulsp::core {

class Once {
public:
    Once() = default;
    ~Once() = default;
    Once(const Once&) = delete;
    Once& operator=(const Once&) = delete;
    Once(Once&&) = delete;
    Once& operator=(Once&&) = delete;

    template <class F>
    void call(F&& fn) {
        for (int seen = state_.load(std::memory_order_acquire); seen != done;) {
            if (seen == running) {
                state_.wait(running, std::memory_order_acquire);
                seen = state_.load(std::memory_order_acquire);
                continue;
            }
            if (!state_.compare_exchange_weak(seen, running, std::memory_order_acquire)) {
                continue; // `seen` is the state now
            }
            try {
                std::forward<F>(fn)();
            } catch (...) {
                settle(idle);
                throw;
            }
            settle(done);
            return;
        }
    }

private:
    static constexpr int idle = 0;
    static constexpr int running = 1;
    static constexpr int done = 2;

    void settle(int state) noexcept {
        state_.store(state, std::memory_order_release);
        state_.notify_all();
    }

    std::atomic<int> state_{idle}; // an int: what a futex waits on
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_ONCE_HPP
