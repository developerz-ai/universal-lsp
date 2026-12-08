#include "runner/parent_watch.hpp"

#include "engine/core/error.hpp"

#include <asio/post.hpp>

#include <cerrno>
#include <csignal>
#include <string>
#include <system_error>

#if defined(__linux__)
#include <sys/prctl.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <sys/event.h>
#include <unistd.h>
#endif

namespace ulsp::runner {

#if defined(__linux__)

ParentWatch::ParentWatch(asio::io_context& io, const std::function<void()>& on_parent_exit) {
    const pid_t parent = ::getppid();
    if (::prctl(PR_SET_PDEATHSIG, SIGTERM) != 0) {
        throw core::IoError("runner::ParentWatch",
                            std::string("prctl(PR_SET_PDEATHSIG) failed: ") +
                                std::system_category().message(errno),
                            "runner mode needs Linux >= 2.1.57; report the kernel in use");
    }
    if (::getppid() != parent) {
        asio::post(io, on_parent_exit); // died before the signal was armed
    }
}

void ParentWatch::cancel() {}

#elif defined(__APPLE__)

ParentWatch::ParentWatch(asio::io_context& io, const std::function<void()>& on_parent_exit)
    : kqueue_(io) {
    const int queue = ::kqueue();
    if (queue < 0) {
        throw core::IoError("runner::ParentWatch",
                            std::string("kqueue() failed: ") +
                                std::system_category().message(errno),
                            "raise the process's descriptor limit");
    }
    kqueue_.assign(queue);

    struct kevent change {};

    EV_SET(&change, ::getppid(), EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, nullptr);
    if (::kevent(queue, &change, 1, nullptr, 0, nullptr) != 0) {
        if (errno == ESRCH) {
            asio::post(io, on_parent_exit); // already gone
            return;
        }
        throw core::IoError("runner::ParentWatch",
                            std::string("kevent(NOTE_EXIT) failed: ") +
                                std::system_category().message(errno),
                            "report the macOS version in use");
    }
    kqueue_.async_wait(asio::posix::stream_descriptor::wait_read,
                       [on_parent_exit](const std::error_code& error) {
                           if (!error) {
                               on_parent_exit();
                           }
                       });
}

void ParentWatch::cancel() {
    std::error_code ignored;
    kqueue_.close(ignored);
}

#else

ParentWatch::ParentWatch(asio::io_context& /*io*/, const std::function<void()>& /*on_exit*/) {}

void ParentWatch::cancel() {}

#endif

} // namespace ulsp::runner
