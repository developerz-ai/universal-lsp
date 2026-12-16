// Whether an entry of an open directory carries a macOS extended ACL.
#ifndef GRAPH_LITE_PERSISTENCE_ACL_MAC_HPP
#define GRAPH_LITE_PERSISTENCE_ACL_MAC_HPP

#ifdef __APPLE__
#include "owned.hpp"

#include <fcntl.h>
#include <sys/acl.h>
#include <sys/param.h>
#include <sys/stat.h>

#include <array>
#include <cerrno>
#include <string>

namespace graph_lite::internal {

// What lstatx_np fills in beside the stat: the entry's ACL, among others.
struct FilesecTraits {
    using Handle = filesec_t;

    static Handle none() noexcept { return nullptr; }

    static void release(Handle security) noexcept { ::filesec_free(security); }
};

using Filesec = Owned<FilesecTraits>;

// 0 when the entry `name` of `directory`, already found to be `expected`, has no
// extended ACL, EPERM when it has one or is another file, an errno when that
// cannot be told. Never opens the entry, whose owner may have left it unreadable.
//
// No call takes a directory and answers with the ACL as libc reads it, so the
// directory is asked for its own path: the caller's may be relative, and the
// working directory is every thread's to change. lstatx_np answers for the ACL
// and the identity at once, so a path that has come to lead elsewhere is refused.
inline int no_extended_acl_at(int directory, const char* name, const struct stat& expected) {
    std::array<char, MAXPATHLEN> parent{};
    if (::fcntl(directory, F_GETPATH, parent.data()) != 0)
        return errno;
    const std::string path = std::string(parent.data()) + "/" + name;
    const Filesec security(::filesec_init());
    if (!security)
        return errno;

    struct stat found {};

    if (::lstatx_np(path.c_str(), &found, security.get()) != 0)
        return errno;
    if (found.st_dev != expected.st_dev || found.st_ino != expected.st_ino)
        return EPERM;
    acl_t raw = nullptr;
    if (::filesec_get_property(security.get(), FILESEC_ACL, &raw) == 0) {
        const Acl acl(raw);
        return EPERM;
    }
    return errno == ENOENT ? 0 : errno; // ENOENT: the entry was found, a list was not
}

} // namespace graph_lite::internal
#endif

#endif // GRAPH_LITE_PERSISTENCE_ACL_MAC_HPP
