#include "engine/core/handles.hpp"

#if !defined(_WIN32)
#include <unistd.h>

namespace ulsp::core {

UniqueFd::~UniqueFd() {
    if (fd_ >= 0) {
        // close() failing on a read-only descriptor has nothing to roll back;
        // the descriptor is released either way (POSIX.1-2024).
        (void)::close(fd_);
    }
}

} // namespace ulsp::core
#endif
