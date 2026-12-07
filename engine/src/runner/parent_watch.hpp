// Private to the runner: end the session when the process that started us
// dies (ADR 0013), so a runner never outlives its CI job or agent sandbox.
//
//   Linux   — PR_SET_PDEATHSIG delivers SIGTERM, which the runner's signal set
//             turns into a clean stop. Caveat: it fires when the parent
//             *thread* that forked us exits.
//   macOS   — a kqueue EVFILT_PROC / NOTE_EXIT on the parent pid, awaited on
//             the I/O loop. Compiled only on macOS; untested here.
//   Windows — nothing to arm: the parent's job object (KILL_ON_JOB_CLOSE) ends
//             us, and its death closes our stdin pipe, which is EOF.
#ifndef ULSP_ENGINE_SRC_RUNNER_PARENT_WATCH_HPP
#define ULSP_ENGINE_SRC_RUNNER_PARENT_WATCH_HPP

#include <asio/io_context.hpp>

#if defined(__APPLE__)
#include <asio/posix/stream_descriptor.hpp>
#endif

#include <functional>

namespace ulsp::runner {

class ParentWatch {
public:
    /// Arms the watch; `on_parent_exit` runs on the I/O thread. On Linux the
    /// death signal arrives as SIGTERM through the runner's signal set, and
    /// `on_parent_exit` runs only if the parent was already gone when arming.
    ParentWatch(asio::io_context& io, const std::function<void()>& on_parent_exit);
    ~ParentWatch() = default;
    ParentWatch(const ParentWatch&) = delete;
    ParentWatch& operator=(const ParentWatch&) = delete;
    ParentWatch(ParentWatch&&) = delete;
    ParentWatch& operator=(ParentWatch&&) = delete;

    /// Stops waiting, so the I/O loop can finish.
    void cancel();

private:
#if defined(__APPLE__)
    asio::posix::stream_descriptor kqueue_;
#endif
};

} // namespace ulsp::runner

#endif // ULSP_ENGINE_SRC_RUNNER_PARENT_WATCH_HPP
