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
    /// Whether `path`, relative to `root`, is spelled as the disk has it, its directories too. What
    /// is above the root is the user's to spell: `c:\src\app` opens `C:\Src\App`. True below a
    /// directory that cannot be listed: then `stat` has the last word.
    bool spell(const std::filesystem::path& root, std::string_view path);

private:
    using Names = std::set<std::string, std::less<>>;

    /// The names in `dir` ("" or with a trailing '/'); null when it cannot be listed.
    const Names* list(const std::filesystem::path& root, const std::string& dir);

    std::optional<RootHandle> root_;
    std::map<std::string, std::optional<Names>> listed_;
};

} // namespace ulsp::workspace::detail

#endif // ULSP_ENGINE_WORKSPACE_STORED_NAMES_HPP
