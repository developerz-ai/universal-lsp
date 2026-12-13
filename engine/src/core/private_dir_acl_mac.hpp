#ifndef ULSP_ENGINE_CORE_PRIVATE_DIR_ACL_MAC_HPP
#define ULSP_ENGINE_CORE_PRIVATE_DIR_ACL_MAC_HPP

#if defined(__APPLE__)
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <sys/acl.h>

#include <cerrno>
#include <filesystem>
#include <type_traits>

namespace ulsp::core::detail {

using Acl = Handle<std::remove_pointer_t<acl_t>, ::acl_free>;

/// Throws when the directory's extended ACL lets its entries be replaced, or
/// cannot be read. Returns whether it allows anything beyond the mode bits.
/// Deny entries (macOS puts `everyone deny delete` on home directories) grant
/// nothing.
inline bool require_stable_acl(const std::filesystem::path& directory) {
    const auto refuse = [&] {
        throw IoError("core::PrivateDir",
                      "staging parent " + directory.string() +
                          " has access rules that may let its entries be replaced",
                      "choose a directory without an access control list");
    };
    const Acl acl(::acl_get_link_np(directory.c_str(), ACL_TYPE_EXTENDED));
    if (!acl) {
        if (errno != ENOENT && errno != ENOTSUP) {
            refuse();
        }
        return false;
    }
    bool grants = false;
    acl_entry_t entry = nullptr;
    for (int which = ACL_FIRST_ENTRY; ::acl_get_entry(acl.get(), which, &entry) == 0;
         which = ACL_NEXT_ENTRY) {
        acl_tag_t tag = ACL_UNDEFINED_TAG;
        acl_permset_t permissions = nullptr;
        if (::acl_get_tag_type(entry, &tag) != 0 || ::acl_get_permset(entry, &permissions) != 0) {
            refuse();
        }
        if (tag != ACL_EXTENDED_ALLOW) {
            continue;
        }
        grants = true;
        for (const acl_perm_t permission : {ACL_ADD_FILE, ACL_ADD_SUBDIRECTORY, ACL_DELETE_CHILD,
                                            ACL_DELETE, ACL_WRITE_SECURITY, ACL_CHANGE_OWNER}) {
            if (::acl_get_perm_np(permissions, permission) != 0) {
                refuse();
            }
        }
    }
    return grants;
}

/// Darwin inheritance can grant access beyond the 0700 mode.
inline bool staging_acl_is_private(int directory) {
    const Acl acl(::acl_get_fd_np(directory, ACL_TYPE_EXTENDED));
    return !acl && (errno == ENOENT || errno == ENOTSUP);
}

/// Removes the entries a new file inherits from its directory. False, with
/// errno set, when it cannot.
inline bool clear_acl(const std::filesystem::path& file) {
    const Acl none(::acl_init(1));
    return none && (::acl_set_link_np(file.c_str(), ACL_TYPE_EXTENDED, none.get()) == 0 ||
                    errno == ENOTSUP);
}

/// Gives `to` exactly the extended ACL of `from`, or none when that has none.
/// False, with errno set, when it cannot.
inline bool copy_acl(const std::filesystem::path& from, const std::filesystem::path& to) {
    const Acl acl(::acl_get_link_np(from.c_str(), ACL_TYPE_EXTENDED));
    if (!acl) {
        return (errno == ENOENT || errno == ENOTSUP) && clear_acl(to);
    }
    return ::acl_set_link_np(to.c_str(), ACL_TYPE_EXTENDED, acl.get()) == 0;
}

} // namespace ulsp::core::detail

#endif // defined(__APPLE__)

#endif // ULSP_ENGINE_CORE_PRIVATE_DIR_ACL_MAC_HPP
