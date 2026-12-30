#include "daemon/descriptor_limit.hpp"

#if !defined(_WIN32)
#include <sys/resource.h>

#include <algorithm>
#endif

namespace ulsp::daemon {

#if defined(_WIN32)

void raise_descriptor_limit() noexcept {}

#else

void raise_descriptor_limit() noexcept {
#if defined(__APPLE__)
    // OPEN_MAX: setrlimit refuses more, whatever the hard limit says.
    constexpr rlim_t enough = 10240;
#else
    constexpr rlim_t enough = 65536;
#endif
    rlimit limit{};
    if (::getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < enough) {
        limit.rlim_cur = std::min(limit.rlim_max, enough);
        static_cast<void>(::setrlimit(RLIMIT_NOFILE, &limit));
    }
}

#endif

} // namespace ulsp::daemon
