#include "engine/core/heap.hpp"

#include <cstdlib> // defines __GLIBC__ on glibc

#if defined(__GLIBC__)
#include <malloc.h>
#endif

// mimalloc's collect, when mimalloc is linked in as the allocator (cli/: the
// release `ulsp` binary); null where it is not (tests, sanitizer builds).
#if defined(__GNUC__) && !defined(_WIN32)
extern "C" void mi_collect(bool force) noexcept __attribute__((weak));
#endif

namespace ulsp::core {

void release_thread_heap() noexcept {
#if defined(__GNUC__) && !defined(_WIN32)
    if (mi_collect != nullptr) {
        mi_collect(true);
    }
#endif
}

void release_free_heap() noexcept {
    release_thread_heap();
#if defined(__GLIBC__)
    static_cast<void>(::malloc_trim(0));
#endif
}

} // namespace ulsp::core
