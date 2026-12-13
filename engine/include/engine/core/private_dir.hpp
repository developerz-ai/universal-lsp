// A directory this process created itself, removed with its contents on scope
// exit (RAII). Creating a directory is atomic and fails when the name exists,
// so a PrivateDir never adopts — and never deletes — anything that was there
// before: the staging area for an export written beside the user's file, and
// `ulsp bench`'s throwaway cache. publish_new and replace then publish a staged file.
#ifndef ULSP_ENGINE_CORE_PRIVATE_DIR_HPP
#define ULSP_ENGINE_CORE_PRIVATE_DIR_HPP

#if !defined(_WIN32)
#include "engine/core/handles.hpp"
#endif

#include <filesystem>
#include <string_view>

namespace ulsp::core {

class PrivateDir {
public:
    /// Creates `<parent>/<prefix><random>`, owner-only from creation, retrying
    /// on a name that exists. Throws IoError when none can be created.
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
    /// parent, which keeps its mode, or create it when absent without replacing
    /// one that appears meanwhile. Refuses a symlink, an extended POSIX ACL, and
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
    void* parent_ = nullptr;
    void* directory_ = nullptr;
#else
    UniqueFd parent_;
    UniqueFd directory_;
#endif
};

#if defined(_WIN32)
/// Verifies the owner and effective grants on a pinned directory or file
/// opened with READ_CONTROL and FILE_READ_ATTRIBUTES.
bool owner_controls_recovery(void* handle, bool directory);
#endif

/// Preserve a regular file's ownership and access rules on its replacement.
void copy_file_access(const std::filesystem::path& staged, const std::filesystem::path& source);

/// Publishes `staged` as `dest`, which must not exist: an atomic no-clobber
/// operation (the staged name goes with its PrivateDir). Throws IoError when
/// `dest` exists, or appears meanwhile.
void publish_new(const std::filesystem::path& staged, const std::filesystem::path& dest);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_PRIVATE_DIR_HPP
