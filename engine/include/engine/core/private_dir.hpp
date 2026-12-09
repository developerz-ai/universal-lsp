// A directory this process created itself, removed with its contents on scope
// exit (RAII). Creating a directory is atomic and fails when the name exists,
// so a PrivateDir never adopts — and never deletes — anything that was there
// before: the staging area for an export written beside the user's file, and
// `ulsp bench`'s throwaway cache. replace_file then publishes a staged file.
#ifndef ULSP_ENGINE_CORE_PRIVATE_DIR_HPP
#define ULSP_ENGINE_CORE_PRIVATE_DIR_HPP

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

private:
    std::filesystem::path path_;
};

/// Renames `staged` over `dest`, which keeps its mode when it exists. A
/// symlinked `dest` is refused (the rename would replace the link). Throws
/// IoError naming `dest`.
void replace_file(const std::filesystem::path& staged, const std::filesystem::path& dest);

/// Publishes `staged` as `dest`, which must not exist: an atomic no-clobber
/// hard link (the staged name goes with its PrivateDir). Throws IoError when
/// `dest` exists, or appears meanwhile.
void publish_new(const std::filesystem::path& staged, const std::filesystem::path& dest);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_PRIVATE_DIR_HPP
