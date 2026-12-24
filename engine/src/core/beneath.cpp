#include "engine/core/beneath.hpp"

#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#endif
#if defined(__linux__)
#include <sys/syscall.h>

#include <cstdint>
#endif

namespace ulsp::core {

namespace fs = std::filesystem;

bool stays_beneath(const fs::path& root, const fs::path& relative) {
    fs::path at = root;
    const fs::path way = relative.parent_path();
    for (const fs::path& part : way) {
        at /= part;
        std::error_code ec;
        // Not is_directory(at): a junction is a type of its own, and no directory.
        if (part == ".." || fs::symlink_status(at, ec).type() != fs::file_type::directory) {
            return false;
        }
    }
    return !relative.is_absolute();
}

#if !defined(_WIN32)
namespace {

#if defined(O_PATH)
constexpr int step_flags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#else
constexpr int step_flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif

/// The kernel allows a ".." that stays below the root. No path of the index has one.
bool goes_up(std::string_view path) noexcept {
    for (;;) {
        const std::size_t slash = path.find('/');
        if (path.substr(0, slash) == "..") {
            return true;
        }
        if (slash == std::string_view::npos) {
            return false;
        }
        path.remove_prefix(slash + 1);
    }
}

/// One directory at a time.
UniqueFd open_stepwise(int root, std::string_view path, int flags) {
    UniqueFd held;
    int at = root;
    for (;;) {
        const std::size_t slash = path.find('/');
        const std::string part(path.substr(0, slash));
        if (slash == std::string_view::npos) {
            return UniqueFd(::openat(at, part.c_str(), flags | O_NOFOLLOW | O_CLOEXEC));
        }
        UniqueFd next(::openat(at, part.c_str(), step_flags));
        if (!next.valid()) {
            return {};
        }
        held = std::move(next);
        at = held.get();
        path.remove_prefix(slash + 1);
    }
}

} // namespace

UniqueFd open_beneath(int root, const fs::path& relative, int flags) noexcept {
    if (goes_up(relative.native())) {
        errno = EXDEV;
        return {};
    }
#if defined(__linux__) && defined(SYS_openat2)
    // struct open_how and RESOLVE_*, linux/openat2.h: newer than some headers.
    struct {
        std::uint64_t flags;
        std::uint64_t mode;
        std::uint64_t resolve;
    } how{};

    constexpr std::uint64_t no_magiclinks = 0x02;
    constexpr std::uint64_t no_symlinks = 0x04;
    constexpr std::uint64_t beneath = 0x08;
    how.flags = static_cast<std::uint64_t>(flags | O_NOFOLLOW | O_CLOEXEC);
    how.resolve = no_magiclinks | no_symlinks | beneath;
    UniqueFd file(
        static_cast<int>(::syscall(SYS_openat2, root, relative.c_str(), &how, sizeof how)));
    // Kernels before 5.6 lack it, and an older container runtime's filter answers EPERM.
    if (file.valid() || (errno != ENOSYS && errno != EPERM)) {
        return file;
    }
#endif
    try {
        return open_stepwise(root, relative.native(), flags);
    } catch (const std::bad_alloc&) {
        errno = ENOMEM;
        return {};
    }
}
#endif

} // namespace ulsp::core
