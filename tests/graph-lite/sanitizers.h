#pragma once
// Which sanitizer a test runs under: GCC says it by a macro, Clang by a feature. For what cannot
// be tested there, as a limit on memory that the sanitizer's own record of each byte is over.

#if defined(__SANITIZE_ADDRESS__)
#define GRAPH_LITE_TEST_ASAN 1
#endif
#if defined(__SANITIZE_THREAD__)
#define GRAPH_LITE_TEST_TSAN 1
#endif
#if defined(__has_feature)
#if __has_feature(address_sanitizer) && !defined(GRAPH_LITE_TEST_ASAN)
#define GRAPH_LITE_TEST_ASAN 1
#endif
#if __has_feature(thread_sanitizer) && !defined(GRAPH_LITE_TEST_TSAN)
#define GRAPH_LITE_TEST_TSAN 1
#endif
#endif
