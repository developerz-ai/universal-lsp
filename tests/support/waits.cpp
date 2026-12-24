#include "waits.hpp"

#if defined(__linux__)
#include <sys/resource.h>
#endif

namespace ulsp::test {

std::optional<std::uint64_t> thread_waits() noexcept {
#if defined(__linux__)
    rusage usage{};
    if (::getrusage(RUSAGE_THREAD, &usage) == 0) {
        return static_cast<std::uint64_t>(usage.ru_nvcsw);
    }
#endif
    return std::nullopt;
}

} // namespace ulsp::test
