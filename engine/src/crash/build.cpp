#include "engine/crash/build.hpp"

#include "crash/record.hpp"

#if !defined(ULSP_COMMIT)
#error "ULSP_COMMIT: engine/CMakeLists.txt defines it for this file"
#endif

namespace ulsp::crash {

std::string_view build_commit() noexcept {
    return ULSP_COMMIT;
}

std::string_view build_platform() noexcept {
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return "windows-x64";
#elif defined(__APPLE__) && defined(__aarch64__)
    return "darwin-arm64";
#elif defined(__APPLE__)
    return "darwin-x64";
#elif defined(__linux__) && defined(__aarch64__)
    return "linux-arm64";
#elif defined(__linux__) && defined(__x86_64__)
    return "linux-x64";
#else
    return "unknown";
#endif
}

std::string_view build_id() noexcept {
    static const std::string_view id = detail::find_build_id();
    return id;
}

} // namespace ulsp::crash
