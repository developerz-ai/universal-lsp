#include "engine/core/private_dir.hpp"

#include "engine/core/error.hpp"

#include <random>
#include <string>
#include <system_error>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace ulsp::core {

namespace fs = std::filesystem;

namespace {

/// Creates `dir` owner-only from the first instant (no window in which a
/// permissive umask leaves it open). false when the name exists.
bool create_private(const fs::path& dir) {
#if defined(_WIN32)
    std::error_code ec;
    return fs::create_directory(dir, ec); // inherits the parent's ACL
#else
    return ::mkdir(dir.c_str(), S_IRWXU) == 0; // mkdir applies umask: 0700 & ~umask
#endif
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
        // An existing file keeps its mode: a 0600 file never becomes 0644.
        fs::permissions(staged, link.permissions(), ec);
        if (ec) {
            throw IoError("core::replace_file",
                          "cannot give " + staged.string() + " the mode of " + dest.string(),
                          "check the directory is writable");
        }
    }
    fs::rename(staged, dest, ec);
    if (ec) {
        throw IoError("core::replace_file", dest.string() + ": cannot replace it",
                      "check the directory is writable");
    }
}

} // namespace ulsp::core
