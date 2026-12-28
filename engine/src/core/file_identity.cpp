#include "engine/core/file_identity.hpp"

#include <system_error>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace ulsp::core {

std::optional<FileIdentity> identify(const std::filesystem::path& file) {
#if defined(_WIN32)
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto time = std::filesystem::last_write_time(file, ec);
    return FileIdentity{0, size, static_cast<std::int64_t>(time.time_since_epoch().count())};
#else
    struct stat st {};

    if (::stat(file.c_str(), &st) != 0) {
        return std::nullopt;
    }
#if defined(__APPLE__)
    const auto& mtime = st.st_mtimespec;
#else
    const auto& mtime = st.st_mtim;
#endif
    return FileIdentity{static_cast<std::uint64_t>(st.st_ino),
                        static_cast<std::uint64_t>(st.st_size),
                        static_cast<std::int64_t>(mtime.tv_sec) * 1'000'000'000 + mtime.tv_nsec};
#endif
}

bool still_is(const std::filesystem::path& file, const std::optional<FileIdentity>& known) {
    return known && identify(file) == known;
}

} // namespace ulsp::core
