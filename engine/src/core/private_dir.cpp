#include "engine/core/private_dir.hpp"

#include "engine/core/error.hpp"

#include <random>
#include <string>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first: sddl.h needs its types.
#include <sddl.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::core {

namespace fs = std::filesystem;

namespace {

/// Creates `dir` owner-only from the first instant: no window in which a
/// permissive umask (POSIX) or an inherited ACL (Windows) leaves it open.
/// false when the name exists.
bool create_private(const fs::path& dir) {
#if defined(_WIN32)
    // A protected DACL (no inheritance from the parent) granting the owner
    // alone full access, to this directory and everything created in it.
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;OW)", SDDL_REVISION_1, &descriptor, nullptr) == 0) {
        throw IoError("core::PrivateDir", "cannot build an owner-only security descriptor",
                      "report it: the descriptor is a constant");
    }
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const BOOL created = CreateDirectoryW(dir.c_str(), &attributes);
    LocalFree(descriptor);
    return created != 0;
#else
    return ::mkdir(dir.c_str(), S_IRWXU) == 0; // mkdir applies umask: 0700 & ~umask
#endif
}

/// Gives `staged` what `dest` grants: its mode and, on POSIX, its owner and
/// group — a new inode would otherwise hand group access to another group.
void take_access(const fs::path& staged, const fs::path& dest, const fs::file_status& status) {
    std::error_code ec;
#if !defined(_WIN32)
    struct stat was {};

    struct stat now {};

    if (::stat(dest.c_str(), &was) == 0 && ::stat(staged.c_str(), &now) == 0 &&
        (was.st_uid != now.st_uid || was.st_gid != now.st_gid) &&
        ::chown(staged.c_str(), was.st_uid, was.st_gid) != 0 &&
        (was.st_mode & (S_IRWXG | S_IRWXO)) != 0) {
        // Its mode grants a group or others access, and that group cannot be
        // given to the new file: replacing it would change who can read it.
        throw IoError("core::replace_file",
                      dest.string() + " is shared with a group this process cannot assign",
                      "edit it by hand, or run as its owner");
    }
#endif
    fs::permissions(staged, status.permissions(), ec);
    if (ec) {
        throw IoError("core::replace_file",
                      "cannot give " + staged.string() + " the mode of " + dest.string(),
                      "check the directory is writable");
    }
}

} // namespace

PrivateDir::PrivateDir(const fs::path& parent, std::string_view prefix) {
    std::random_device seed;
    constexpr int attempts = 16;
    for (int i = 0; i < attempts; ++i) {
        fs::path candidate = parent / (std::string(prefix) + std::to_string(seed()));
        if (create_private(candidate)) {
            path_ = std::move(candidate);
            return;
        }
    }
    throw IoError("core::PrivateDir", "cannot create a private directory in " + parent.string(),
                  "check that the directory exists and is writable");
}

PrivateDir::~PrivateDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
}

void replace_file(const fs::path& staged, const fs::path& dest) {
    std::error_code ec;
    const fs::file_status link = fs::symlink_status(dest, ec);
    if (fs::is_symlink(link)) {
        throw IoError("core::replace_file", dest.string() + " is a symbolic link",
                      "write to the file it points at, or remove the link");
    }
    if (fs::exists(link)) {
        take_access(staged, dest, link); // a 0600 file never becomes 0644
    }
    fs::rename(staged, dest, ec);
    if (ec) {
        throw IoError("core::replace_file", dest.string() + ": cannot replace it",
                      "check the directory is writable");
    }
}

void publish_new(const fs::path& staged, const fs::path& dest) {
    std::error_code ec;
    fs::create_hard_link(staged, dest, ec); // fails, atomically, when dest exists
    if (ec == std::errc::file_exists) {
        throw IoError("core::publish_new", dest.string() + " already exists",
                      "remove it first, or choose a new path");
    }
    if (ec) {
        throw IoError("core::publish_new",
                      dest.string() + ": cannot create it (" + ec.message() + ")",
                      "check the directory is writable");
    }
}

} // namespace ulsp::core
