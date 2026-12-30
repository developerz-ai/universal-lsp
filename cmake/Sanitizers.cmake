# ASan/UBSan are wired in from the first commit, not added after the first
# mystery crash: the hot paths here are arena/pmr allocation and a CSR adjacency
# structure indexed by raw offsets, where a use-after-free reads as "wrong
# answer" rather than a crash.
add_library(ulsp_sanitizers INTERFACE)

if(NOT ULSP_SANITIZE STREQUAL "OFF")
    target_compile_options(ulsp_sanitizers INTERFACE
        -fsanitize=${ULSP_SANITIZE}
        -fno-omit-frame-pointer
        -fno-sanitize-recover=all)
    target_link_options(ulsp_sanitizers INTERFACE -fsanitize=${ULSP_SANITIZE})
    if(ULSP_SANITIZE STREQUAL "thread")
        # GCC says it, and Clang from 22 on; what a test leaves out there, it leaves out under both.
        target_compile_definitions(ulsp_sanitizers INTERFACE __SANITIZE_THREAD__=1)
        # Clang's runtime for it has an `operator new` too, not weak as ASan's is and linked before
        # ours: a test that counts or refuses allocations would not link, or lose its own. Without
        # it the standard library's calls malloc, which the sanitizer watches all the same.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            target_link_options(ulsp_sanitizers INTERFACE -fno-sanitize-link-c++-runtime)
        endif()
    endif()
    message(STATUS "Sanitizers: ${ULSP_SANITIZE}")
endif()
