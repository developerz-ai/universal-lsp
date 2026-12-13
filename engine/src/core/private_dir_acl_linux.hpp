#ifndef ULSP_ENGINE_CORE_PRIVATE_DIR_ACL_LINUX_HPP
#define ULSP_ENGINE_CORE_PRIVATE_DIR_ACL_LINUX_HPP

#if defined(__linux__)
#include <sys/xattr.h>

#include <cerrno>
#include <filesystem>
#include <string>

namespace ulsp::core::detail {

inline constexpr const char* access_acl = "system.posix_acl_access";

/// Removes the access ACL a new file takes from its directory's default ACL.
/// False, with errno set, when it cannot.
inline bool clear_acl(const std::filesystem::path& file) noexcept {
    return ::lremovexattr(file.c_str(), access_acl) == 0 || errno == ENODATA || errno == ENOTSUP;
}

/// Gives `to` exactly the access ACL of `from`, or none when that has none.
/// False, with errno set, when it cannot.
inline bool copy_acl(const std::filesystem::path& from, const std::filesystem::path& to) {
    const auto size = ::lgetxattr(from.c_str(), access_acl, nullptr, 0);
    if (size < 0) {
        return (errno == ENODATA || errno == ENOTSUP) && clear_acl(to);
    }
    // One that grows between the two calls fails with ERANGE.
    std::string acl(static_cast<std::size_t>(size), '\0');
    const auto read = ::lgetxattr(from.c_str(), access_acl, acl.data(), acl.size());
    return read >= 0 &&
           ::lsetxattr(to.c_str(), access_acl, acl.data(), static_cast<std::size_t>(read), 0) == 0;
}

} // namespace ulsp::core::detail

#endif // defined(__linux__)

#endif // ULSP_ENGINE_CORE_PRIVATE_DIR_ACL_LINUX_HPP
