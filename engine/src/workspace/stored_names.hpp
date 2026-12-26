// How the disk spells a path. On a volume that ignores case, `a.c` still opens once the file is
// called `A.c`, and `src/a.c` once its directory is `Src`: only a listing says which name is there.
// An event names the old one too, and asked by `stat` alone both would be files of the workspace.
#ifndef ULSP_ENGINE_WORKSPACE_STORED_NAMES_HPP
#define ULSP_ENGINE_WORKSPACE_STORED_NAMES_HPP

#include "workspace/dir_reader.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace ulsp::workspace::detail {

/// The volumes of these systems ignore case unless they were made otherwise. Elsewhere `stat`
/// answers for the one name there is.
#if defined(_WIN32) || defined(__APPLE__)
inline constexpr bool volumes_ignore_case = true;
#else
inline constexpr bool volumes_ignore_case = false;
#endif

/// For the paths of one batch of changes: each directory is listed once.
class StoredNames {
public:
    /// What `path`, relative to `root`, is now; nullopt when it is gone. Gone, too, when a
    /// directory on the way became a link: an event can still name what was below it, and its layer
    /// of ignore rules is still there, but the path leads to somebody else's file. And when the
    /// disk spells it otherwise: `elsewhere` says where it is then.
    core::Result<std::optional<PathInfo>> stat(const std::filesystem::path& root,
                                               const std::string& path);

    /// The directories, "" or with a trailing '/', to list for what `stat` was asked under a name
    /// they do not have: the new name of `a.c` that is `A.c` now, or a file that changed and was
    /// reported by its short name (`PROGRA~1`).
    const std::set<std::string>& elsewhere() const noexcept { return elsewhere_; }

    /// The directory that does not list what `path` names in it; nullopt when the disk has every
    /// name of `path` so. What is above the root is the user's to spell: `c:\src\app` opens
    /// `C:\Src\App`. Nullopt below a directory that cannot be listed: then `stat` has the last
    /// word.
    std::optional<std::string> denied_in(const std::filesystem::path& root, std::string_view path);

private:
    using Names = std::set<std::string, std::less<>>;

    /// The names in `dir` ("" or with a trailing '/'); null when it cannot be listed.
    const Names* list(const std::filesystem::path& root, const std::string& dir);

    std::optional<RootHandle> root_;
    std::map<std::string, std::optional<Names>> listed_;
    std::set<std::string> elsewhere_;
};

} // namespace ulsp::workspace::detail

#endif // ULSP_ENGINE_WORKSPACE_STORED_NAMES_HPP
