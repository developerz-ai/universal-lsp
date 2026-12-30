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
        # Clang's runtime for it defines `operator new` too, and not weakly as ASan's does: a test
        # that counts or refuses allocations keeps its own, the first the linker meets.
        if(NOT APPLE)
            target_link_options(ulsp_sanitizers INTERFACE LINKER:-z,muldefs)
        endif()
    endif()
    message(STATUS "Sanitizers: ${ULSP_SANITIZE}")
endif()
