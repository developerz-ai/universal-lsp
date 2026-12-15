#include "huge_pages.hpp"

#include <cstdint>

#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace graph_lite::internal {

void advise_huge(void* data, size_t bytes) noexcept {
#if defined(__linux__) && defined(MADV_HUGEPAGE)
    if (data == nullptr)
        return;
    const HugeRange range = huge_range(reinterpret_cast<uintptr_t>(data), bytes);
    if (range.length > 0) // a refusal (no THP in this kernel) changes nothing
        static_cast<void>(
            ::madvise(static_cast<char*>(data) + range.offset, range.length, MADV_HUGEPAGE));
#else
    static_cast<void>(data);
    static_cast<void>(bytes);
#endif
}

} // namespace graph_lite::internal
