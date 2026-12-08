#include "engine/core/heap.hpp"

#include <cstdlib> // defines __GLIBC__ on glibc

#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace ulsp::core {

void release_free_heap() noexcept {
#if defined(__GLIBC__)
    static_cast<void>(::malloc_trim(0));
#endif
}

} // namespace ulsp::core
