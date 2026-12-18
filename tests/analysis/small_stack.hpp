// A thread with a small stack, for walks that must not recurse on what the
// input nests.
#ifndef ULSP_TESTS_ANALYSIS_SMALL_STACK_HPP
#define ULSP_TESTS_ANALYSIS_SMALL_STACK_HPP

#include <gtest/gtest.h>

#if defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#endif

#include <cstddef>

namespace ulsp::analysis::test {

/// Runs `body` on a thread with a stack of `bytes` (POSIX; elsewhere on this
/// thread, where Windows' own 1 MiB is the small stack already).
template <class Body>
void on_a_stack_of(std::size_t bytes, Body body) {
#if defined(__unix__) || defined(__APPLE__)
    pthread_attr_t attributes;
    ASSERT_EQ(pthread_attr_init(&attributes), 0);
    ASSERT_EQ(pthread_attr_setstacksize(&attributes, bytes), 0);
    pthread_t thread{};
    const auto run = [](void* arg) -> void* {
        (*static_cast<Body*>(arg))();
        return nullptr;
    };
    ASSERT_EQ(pthread_create(&thread, &attributes, run, &body), 0);
    ASSERT_EQ(pthread_join(thread, nullptr), 0);
    ASSERT_EQ(pthread_attr_destroy(&attributes), 0);
#else
    (void)bytes;
    body();
#endif
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_SMALL_STACK_HPP
