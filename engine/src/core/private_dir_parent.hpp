// Whether another account could replace an entry on the way to a staging
// directory. POSIX only, private to engine/src/core.
#ifndef ULSP_ENGINE_CORE_PRIVATE_DIR_PARENT_HPP
#define ULSP_ENGINE_CORE_PRIVATE_DIR_PARENT_HPP

#if !defined(_WIN32)
#include "engine/core/error.hpp"
#include "engine/core/shell_word.hpp"

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(__linux__)
#include "private_dir_acl_linux.hpp"
#elif defined(__APPLE__)
#include "private_dir_acl_mac.hpp"
#endif

namespace ulsp::core::detail {

/// Read directly, not through getpwent: that is not thread-safe, may ask a
/// network directory, and in the static musl release sees only these files.
struct AccountFiles {
    std::filesystem::path passwd = "/etc/passwd";
    std::filesystem::path group = "/etc/group";
};

inline std::optional<unsigned long> account_id(const std::string& field) {
    unsigned long id = 0;
    const char* const end = field.data() + field.size();
    const auto [stop, error] = std::from_chars(field.data(), end, id);
    return error == std::errc{} && stop == end ? std::optional(id) : std::nullopt;
}

/// The colon-separated fields of each line. nullopt when the file cannot be read
/// or any line is not a plain `name:password:id:…` entry: a NIS `+` line adds
/// accounts that are not listed here.
inline std::optional<std::vector<std::vector<std::string>>>
read_accounts(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in.is_open()) {
        return std::nullopt;
    }
    std::vector<std::vector<std::string>> entries;
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line.front() == '#') {
            continue;
        }
        std::vector<std::string> fields;
        std::istringstream split(line);
        for (std::string field; std::getline(split, field, ':');) {
            fields.push_back(field);
        }
        if (fields.size() < 3 || !account_id(fields[2])) {
            return std::nullopt;
        }
        entries.push_back(std::move(fields));
    }
    return in.bad() ? std::nullopt : std::optional(std::move(entries));
}

/// Whether `group` is the user private group of `user`: the user's primary group,
/// no other account's, and without another member. False whenever the local files
/// do not show that, as for an account that only LDAP knows. They cannot show an
/// LDAP account whose primary group has the number of a local private one.
inline bool is_private_group(const AccountFiles& files, uid_t user, gid_t group) {
    const auto accounts = read_accounts(files.passwd);
    const auto groups = read_accounts(files.group);
    if (!accounts || !groups) {
        return false;
    }
    std::set<std::string> names; // an account may have several
    bool primary = false;
    for (const auto& account : *accounts) {
        const auto primary_group = account.size() > 3 ? account_id(account[3]) : std::nullopt;
        const bool own = account_id(account[2]) == user;
        if (!primary_group || (!own && *primary_group == group)) {
            return false;
        }
        if (own) {
            names.insert(account[0]);
            primary = primary || *primary_group == group;
        }
    }
    bool listed = false;
    for (const auto& entry : *groups) {
        if (account_id(entry[2]) != group) {
            continue;
        }
        listed = true;
        std::istringstream members(entry.size() > 3 ? entry[3] : "");
        for (std::string member; std::getline(members, member, ',');) {
            if (!names.contains(member)) {
                return false;
            }
        }
    }
    return primary && listed;
}

/// Whether the group bits of `directory` speak for its owning group alone. With
/// a POSIX ACL they are the mask of every named user and group.
inline bool group_bits_are_the_groups([[maybe_unused]] const std::filesystem::path& directory) {
#if defined(__linux__)
    return ::lgetxattr(directory.c_str(), access_acl, nullptr, 0) < 0 &&
           (errno == ENODATA || errno == ENOTSUP);
#else
    return true; // macOS: require_stable_acl reads its list
#endif
}

/// Throws unless every directory on the way to `path` (canonical) keeps its
/// entries from other unprivileged accounts. Sticky shared directories like /tmp
/// are safe when owned by root or this process's account.
///
/// Below a directory only its owner can traverse, write bits are not checked: a
/// path through it resolves for nobody else, and on Linux its mode bounds its ACL
/// too. That does not cover an account that gets in without the path: through a
/// descriptor or working directory from when the directory was open to it, a bind
/// mount (a container's volume), or a chmod after this check. So a directory
/// another account owns is refused even there: it is the sign of such a way in.
inline void require_stable_parent(const std::filesystem::path& path,
                                  const AccountFiles& accounts = {}) {
    bool reachable = true;
    std::filesystem::path component;
    for (const auto& part : path) {
        component /= part;

        struct stat info {};

        if (::lstat(component.c_str(), &info) != 0) {
            throw IoError("core::PrivateDir",
                          "cannot inspect staging parent " + component.string() + " (" +
                              std::system_category().message(errno) + ")",
                          "check that the directory exists and is accessible");
        }
        std::array<char, 8> mode{};
        std::snprintf(mode.data(), mode.size(), "%04o",
                      static_cast<unsigned>(info.st_mode & 07777));
        const auto refuse = [&](const std::string& reason, const std::string& fix) {
            throw IoError("core::PrivateDir",
                          "unsafe staging parent " + component.string() + " (mode " + mode.data() +
                              "): " + reason,
                          fix);
        };
        if (!S_ISDIR(info.st_mode)) {
            refuse("it is not a directory", "check whether it was replaced before retrying");
        }
        const bool own = info.st_uid == ::geteuid();
        if (!own && info.st_uid != 0) {
            refuse("it belongs to uid " + std::to_string(info.st_uid) +
                       ", who could replace its entries",
                   "choose a directory that you or root own, under such directories only");
        }
#if defined(__APPLE__)
        const bool only_mode_grants = !require_stable_acl(component);
#else
        constexpr bool only_mode_grants = true;
#endif
        const bool others = (info.st_mode & S_IWOTH) != 0;
        if (reachable && (info.st_mode & S_ISVTX) == 0 &&
            (others || (info.st_mode & S_IWGRP) != 0)) {
            const bool group = (info.st_mode & S_IWGRP) != 0 &&
                               !(own && group_bits_are_the_groups(component) &&
                                 is_private_group(accounts, info.st_uid, info.st_gid));
            if (group || others) {
                const std::string command = std::string("chmod ") + (group ? "g" : "") +
                                            (others ? "o" : "") + "-w " +
                                            shell_word(component.string());
                refuse(others ? "every account can replace its entries"
                              : "its group " + std::to_string(info.st_gid) +
                                    " is not shown to be yours alone, and can replace its entries",
                       own ? "run `" + command + "`"
                           : "run `sudo " + command + "`, or choose another directory");
            }
        }
        if (only_mode_grants && own && (info.st_mode & (S_IXGRP | S_IXOTH)) == 0) {
            reachable = false;
        }
    }
}

} // namespace ulsp::core::detail

#endif // !defined(_WIN32)

#endif // ULSP_ENGINE_CORE_PRIVATE_DIR_PARENT_HPP
