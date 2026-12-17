#include "watch/marker_dir.hpp"

#include "engine/core/error.hpp"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#if defined(__APPLE__)
#include <sys/acl.h>
#endif
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <memory>
#include <system_error>
#include <type_traits>

namespace ulsp::watch {
namespace {

/// Whether an access control list of `dir` lets some account add, remove or rename
/// what is in it: the mode bits do not say. Only macOS keeps such lists on the paths
/// it watches here; elsewhere no watcher uses markers.
bool lets_others_change(const std::filesystem::path& dir) {
#if defined(__APPLE__)
    const std::unique_ptr<std::remove_pointer_t<acl_t>, decltype([](acl_t a) { ::acl_free(a); })>
        acl(::acl_get_link_np(dir.c_str(), ACL_TYPE_EXTENDED));
    if (acl == nullptr) {
        return errno != ENOENT; // ENOENT: no list at all; any other failure, assume the worst
    }
    bool lets = false;
    acl_entry_t entry = nullptr;
    for (int which = ACL_FIRST_ENTRY; !lets && ::acl_get_entry(acl.get(), which, &entry) == 0;
         which = ACL_NEXT_ENTRY) {
        acl_tag_t tag{};
        acl_permset_t perms = nullptr;
        if (::acl_get_tag_type(entry, &tag) != 0 || ::acl_get_permset(entry, &perms) != 0) {
            lets = true;
            break;
        }
        lets = tag == ACL_EXTENDED_ALLOW && (::acl_get_perm_np(perms, ACL_DELETE_CHILD) == 1 ||
                                             ::acl_get_perm_np(perms, ACL_ADD_FILE) == 1 ||
                                             ::acl_get_perm_np(perms, ACL_ADD_SUBDIRECTORY) == 1 ||
                                             ::acl_get_perm_np(perms, ACL_DELETE) == 1);
    }
    return lets;
#else
    static_cast<void>(dir);
    return false;
#endif
}

[[noreturn]] void fail(const std::string& path, const std::string& why) {
    throw core::IoError("watch::MarkerDir", "cannot use a directory like '" + path + "': " + why,
                        "check TMPDIR names a writable directory");
}

} // namespace

MarkerDir::MarkerDir(const std::filesystem::path& parent) {
    std::error_code ec;
    const auto real = std::filesystem::canonical(parent, ec);
    if (ec) {
        fail(parent.string(), ec.message());
    }

    // Every directory on the way: one another account could rename or replace would
    // let it put a directory of its own where the markers are looked for.
    for (std::filesystem::path at = real;; at = at.parent_path()) {
        struct stat dir {};

        if (::stat(at.c_str(), &dir) != 0) {
            fail(at.string(), std::system_category().message(errno));
        }
        const bool others_write = (dir.st_mode & (S_IWGRP | S_IWOTH)) != 0;
        if ((dir.st_uid != ::geteuid() && dir.st_uid != 0) ||
            (others_write && (dir.st_mode & S_ISVTX) == 0) || lets_others_change(at)) {
            fail(at.string(), "another account can rename what is in it, or it");
        }
        if (at == at.root_path()) {
            break;
        }
    }
    path_ = (real / "ulsp-watch-XXXXXX").string();
    if (::mkdtemp(path_.data()) == nullptr) {
        fail(path_, std::system_category().message(errno));
    }
    dir_ = core::UniqueFd(::open(path_.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    struct stat info {};

    if (!dir_.valid() || ::fstat(dir_.get(), &info) != 0) {
        fail(path_, std::system_category().message(errno));
    }
    if (info.st_uid != ::geteuid() || (info.st_mode & (S_IRWXG | S_IRWXO)) != 0) {
        fail(path_, "another one was put in its place");
    }
    volume_ = info.st_dev;
    inode_ = info.st_ino;
}

MarkerDir::~MarkerDir() {
    if (in_place()) {
        ::rmdir(path_.c_str()); // never a symbolic link, nor a directory with anything in it
    }
}

bool MarkerDir::in_place() const noexcept {
    // The open descriptor keeps the inode: its number names no other directory.
    struct stat now {};

    return ::lstat(path_.c_str(), &now) == 0 && now.st_dev == volume_ && now.st_ino == inode_;
}

bool MarkerDir::holds(std::string_view absolute) const noexcept {
    return absolute.starts_with(path_) &&
           (absolute.size() == path_.size() || absolute[path_.size()] == '/');
}

std::uint64_t MarkerDir::number(std::string_view absolute) const noexcept {
    if (!holds(absolute) || absolute.size() == path_.size()) {
        return 0;
    }
    const std::string_view name = absolute.substr(path_.size() + 1);
    std::uint64_t number = 0;
    const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), number);
    return error == std::errc{} && end == name.data() + name.size() ? number : 0;
}

bool MarkerDir::put(std::uint64_t number) const noexcept {
    if (!in_place()) {
        return false;
    }
    const std::string name = std::to_string(number);
    const core::UniqueFd file(::openat(dir_.get(), name.c_str(),
                                       O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (!file.valid()) {
        return false;
    }
    if (::write(file.get(), ".", 1) != 1) {
        remove(number);
        return false;
    }
    return true;
}

void MarkerDir::remove(std::uint64_t number) const noexcept {
    ::unlinkat(dir_.get(), std::to_string(number).c_str(), 0);
}

std::unique_ptr<MarkerDir> marker_dir_in(const std::filesystem::path& parent) {
    try {
        return std::make_unique<MarkerDir>(parent);
    } catch (const core::IoError&) {
        return nullptr; // a read-only or missing TMPDIR is no reason not to serve a checkout
    }
}

} // namespace ulsp::watch
