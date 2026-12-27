// Who may write to a directory on NFS. Its mode bits alone do not say: a server may have ACLs of
// its own, whose entries for one account no mode shows. So the ACL is asked for, by the protocol
// the mount speaks, and where the server tells none the directory is not trusted.
#include "cache/marker_posix.hpp"

#include <linux/limits.h>
#include <sys/xattr.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace ulsp::cache::detail::marker_posix {
namespace {

/// The next number of XDR (RFC 4506): four bytes, the highest first.
std::optional<std::uint32_t> take_number(std::string_view& xdr) {
    if (xdr.size() < 4) {
        return std::nullopt;
    }
    std::uint32_t out = 0;
    for (const char byte : xdr.substr(0, 4)) {
        out = out << 8U | static_cast<std::uint8_t>(byte);
    }
    xdr.remove_prefix(4);
    return out;
}

} // namespace

bool only_owner_writes(std::string_view nfs4_acl) {
    // RFC 8881, 6.2.1: what makes, removes or renames an entry, or gives that right away.
    constexpr std::uint32_t add_file = 0x2;
    constexpr std::uint32_t add_subdirectory = 0x4;
    constexpr std::uint32_t delete_child = 0x40;
    constexpr std::uint32_t delete_itself = 0x10000;
    constexpr std::uint32_t write_acl = 0x40000;
    constexpr std::uint32_t write_owner = 0x80000;
    constexpr std::uint32_t writes =
        add_file | add_subdirectory | delete_child | delete_itself | write_acl | write_owner;
    constexpr std::uint32_t allow = 0;
    constexpr std::uint32_t alarm = 3; // the last of deny, audit and alarm, which give nothing

    const auto entries = take_number(nfs4_acl);
    if (!entries || *entries == 0) {
        return false; // somebody made this directory, so an entry lets them
    }
    for (std::uint32_t i = 0; i < *entries; ++i) {
        const auto type = take_number(nfs4_acl);
        // One that is for new entries only may reach a staged file: it counts as well.
        const auto flags = take_number(nfs4_acl);
        const auto mask = take_number(nfs4_acl);
        const auto length = take_number(nfs4_acl);
        if (!type || !flags || !mask || !length || *type > alarm) {
            return false;
        }
        const std::size_t padded = (std::size_t{*length} + 3) / 4 * 4;
        if (padded > nfs4_acl.size()) {
            return false;
        }
        const auto who = nfs4_acl.substr(0, *length);
        nfs4_acl.remove_prefix(padded);
        if (*type == allow && who != "OWNER@" && (*mask & writes) != 0) {
            return false;
        }
    }
    return nfs4_acl.empty();
}

bool only_owner_writes_nfs(int directory) {
    const auto path = descriptor_path(directory);
    std::array<char, XATTR_SIZE_MAX> acl{};
    const auto size = ::getxattr(path.c_str(), "system.nfs4_acl", acl.data(), acl.size());
    if (size >= 0) {
        return only_owner_writes({acl.data(), static_cast<std::size_t>(size)});
    }
    if (errno != ENOTSUP) {
        return false;
    }
    // Version 3 has the ACLs of POSIX beside the protocol, and there the group's bits are the most
    // that any named account gets: the mode says it all.
    return ::getxattr(path.c_str(), "system.posix_acl_access", nullptr, 0) >= 0 || errno == ENODATA;
}

} // namespace ulsp::cache::detail::marker_posix
