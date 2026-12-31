// A directory this process created itself, removed with its contents on scope
// exit (RAII). Creating a directory is atomic and fails when the name exists,
// so a PrivateDir never adopts — and never deletes — anything that was there
// before: the staging area for an export written beside the user's file, and
// `ulsp bench`'s throwaway cache. publish_new and replace then publish a staged file.
#ifndef ULSP_ENGINE_CORE_PRIVATE_DIR_HPP
#define ULSP_ENGINE_CORE_PRIVATE_DIR_HPP

#include "engine/core/handles.hpp"

#include <filesystem>
#include <string_view>
#include <system_error>

namespace ulsp::core {

class PrivateDir {
public:
    /// Creates `<parent>/<prefix><random>`, owner-only from creation, retrying
    /// on a name that exists. Throws IoError when none can be created, or when
    /// another unprivileged account could replace a directory on the way to it.
    PrivateDir(const std::filesystem::path& parent, std::string_view prefix);
    ~PrivateDir();
    PrivateDir(const PrivateDir&) = delete;
    PrivateDir& operator=(const PrivateDir&) = delete;
    PrivateDir(PrivateDir&&) = delete;
    PrivateDir& operator=(PrivateDir&&) = delete;

    const std::filesystem::path& path() const noexcept { return path_; }

    /// Atomically publish a staged basename in the originally opened parent.
    /// Both arguments are basenames and the destination must be absent.
    /// Success confirms the requested path names the published file. If the
    /// path moved, report an error and leave the file in the pinned parent.
    void publish_new(const std::filesystem::path& staged_name,
                     const std::filesystem::path& dest_name) const;

    /// Publish a staged basename over a regular file of the originally opened
    /// parent, which keeps its access as `copy_file_access` does, or create it when
    /// absent without replacing one that appears meanwhile. Refuses a symlink, and
    /// a requested path that no longer names that parent: a retargeted link
    /// never redirects the replacement.
    void replace(const std::filesystem::path& staged_name,
                 const std::filesystem::path& dest_name) const;

    /// Retain recoverable user files when a publication cannot restore them.
    void keep_contents(bool keep) noexcept { keep_contents_ = keep; }

private:
    /// Whether the parent as requested still is the directory opened.
    bool parent_unchanged() const;

    std::filesystem::path path_;
    /// The parent as the caller spelled it, made absolute: publish_new checks
    /// the published file through it, so a retargeted link is reported.
    std::filesystem::path requested_parent_;
    bool keep_contents_ = false;
#if defined(_WIN32)
    WinHandle parent_;
    WinHandle directory_;
#else
    UniqueFd parent_;
    UniqueFd directory_;
#endif
};

#if defined(_WIN32)
/// A security descriptor granting the current user full access and nobody else
/// anything, inheriting nothing: for what ulsp creates that holds private data.
/// With `directory`, what is created inside inherits the same. Throws IoError.
WinLocal owner_only_descriptor(bool directory);

/// Verifies the owner and effective grants on a pinned directory or file
/// opened with READ_CONTROL and FILE_READ_ATTRIBUTES.
bool owner_controls_recovery(void* handle, bool directory);
#endif

/// Whether this user owns `dir` itself, not what a link there names.
bool owned_by_user(const std::filesystem::path& dir);

/// Why this user may not make a file in the directory `dir`; no error when they may, and
/// always on Windows, where only trying tells.
std::error_code writing_refused(const std::filesystem::path& dir);

/// Creates `dir` and its missing parents for ulsp's own state: owner-only from
/// creation, whatever the umask (POSIX) or inherited list (Windows: the user
/// owns it and alone has access). One that exists keeps its access.
std::error_code create_private_directories(const std::filesystem::path& dir);

/// Gives `staged` the owner, mode and access control list of the regular file it
/// replaces; a list `staged` inherited from its directory goes. Throws IoError
/// naming `source` when any of it cannot be kept.
void copy_file_access(const std::filesystem::path& staged, const std::filesystem::path& source);

#if defined(_WIN32)
/// The same for the directory `made`, which is new and has nothing in it, and the directory
/// `source`.
void copy_directory_access(const std::filesystem::path& made, const std::filesystem::path& source);
#endif

/// Publishes `staged` as `dest`, which must not exist: an atomic no-clobber
/// operation (the staged name goes with its PrivateDir). Throws IoError when
/// `dest` exists, or appears meanwhile.
void publish_new(const std::filesystem::path& staged, const std::filesystem::path& dest);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_PRIVATE_DIR_HPP
