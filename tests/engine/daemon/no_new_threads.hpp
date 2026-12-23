// While one lives, this process starts no thread: what the kernel says to a user at the
// limit of theirs. Linux only.
#ifndef ULSP_TESTS_ENGINE_DAEMON_NO_NEW_THREADS_HPP
#define ULSP_TESTS_ENGINE_DAEMON_NO_NEW_THREADS_HPP

#if defined(__linux__)

#include <gtest/gtest.h>
#include <sys/resource.h>

#include <system_error>
#include <thread>

namespace ulsp::test {

class NoNewThreads {
public:
    NoNewThreads() {
        EXPECT_EQ(::getrlimit(RLIMIT_NPROC, &before_), 0);
        const rlimit none{0, before_.rlim_max};
        EXPECT_EQ(::setrlimit(RLIMIT_NPROC, &none), 0);
    }

    ~NoNewThreads() { EXPECT_EQ(::setrlimit(RLIMIT_NPROC, &before_), 0); }

    NoNewThreads(const NoNewThreads&) = delete;
    NoNewThreads& operator=(const NoNewThreads&) = delete;
    NoNewThreads(NoNewThreads&&) = delete;
    NoNewThreads& operator=(NoNewThreads&&) = delete;

    /// Not for root: skip the test then.
    static bool binds() {
        try {
            std::thread([] {}).join();
        } catch (const std::system_error&) {
            return true;
        }
        return false;
    }

private:
    rlimit before_{};
};

} // namespace ulsp::test

#endif
#endif // ULSP_TESTS_ENGINE_DAEMON_NO_NEW_THREADS_HPP
