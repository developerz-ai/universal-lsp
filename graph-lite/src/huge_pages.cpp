#include "huge_pages.hpp"

#include <cstdint>

#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace graph_lite::internal {

void advise_huge(void* data, size_t bytes) noexcept {
#if defined(__linux__) && defined(MADV_HUGEPAGE)
    if (data == nullptr || bytes < kHugeAdviceFrom)
        return;
    // Whole large pages inside the range only: the hint must not reach a
    // neighbouring allocation.
    constexpr uintptr_t kLargePage = uintptr_t{2} << 20;
    const auto first = reinterpret_cast<uintptr_t>(data);
    const uintptr_t begin = (first + kLargePage - 1) & ~(kLargePage - 1);
    const uintptr_t end = (first + bytes) & ~(kLargePage - 1);
    if (begin < end) // a refusal (no THP in this kernel) changes nothing
        static_cast<void>(
            ::madvise(static_cast<char*>(data) + (begin - first), end - begin, MADV_HUGEPAGE));
#else
    static_cast<void>(data);
    static_cast<void>(bytes);
#endif
}

} // namespace graph_lite::internal
