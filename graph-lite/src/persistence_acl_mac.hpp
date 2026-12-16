// Whether an entry of an open directory carries a macOS extended ACL.
#ifndef GRAPH_LITE_PERSISTENCE_ACL_MAC_HPP
#define GRAPH_LITE_PERSISTENCE_ACL_MAC_HPP

#ifdef __APPLE__
#include <sys/attr.h>
#include <unistd.h>

#include <cerrno>

namespace graph_lite::internal {

// 0 when the entry `name` of `directory` has no extended ACL, EPERM when it
// has one, an errno when that cannot be told. Never opens the entry, whose
// owner may have left it unreadable, and never follows a symlink.
inline int no_extended_acl_at(int directory, const char* name) {
    // An entry without a list and a volume that cannot keep one both answer the
    // second question with nothing, so the volume is asked first.
    struct attrlist wanted {};

    wanted.bitmapcount = ATTR_BIT_MAP_COUNT;
    wanted.volattr = ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES;

    struct {
        u_int32_t size;
        vol_capabilities_attr_t can;
    } volume{};

    if (::fgetattrlist(directory, &wanted, &volume, sizeof(volume), 0) != 0)
        return errno;
    constexpr int interfaces = VOL_CAPABILITIES_INTERFACES;
    if (volume.size != sizeof(volume) ||
        (volume.can.valid[interfaces] & VOL_CAP_INT_EXTENDED_SECURITY) == 0)
        return ENOTSUP;
    if ((volume.can.capabilities[interfaces] & VOL_CAP_INT_EXTENDED_SECURITY) == 0)
        return 0;

    wanted = {};
    wanted.bitmapcount = ATTR_BIT_MAP_COUNT;
    wanted.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_EXTENDED_SECURITY;

    // No room for the list itself: what came back is all that is asked, and the
    // system cuts the rest off without an error.
    struct {
        u_int32_t size;
        attribute_set_t returned;
    } entry{};

    if (::getattrlistat(directory, name, &wanted, &entry, sizeof(entry), FSOPT_NOFOLLOW) != 0)
        return errno;
    if (entry.size < sizeof(entry))
        return EIO;
    return (entry.returned.commonattr & ATTR_CMN_EXTENDED_SECURITY) != 0 ? EPERM : 0;
}

} // namespace graph_lite::internal
#endif

#endif // GRAPH_LITE_PERSISTENCE_ACL_MAC_HPP
