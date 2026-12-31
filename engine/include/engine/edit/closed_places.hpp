// Where nothing is written and nothing moved, whoever asks: a hook in `.git/hooks` is run by the
// next `git commit`, so a tool that may move files of code would be one that runs any program.
#ifndef ULSP_ENGINE_EDIT_CLOSED_PLACES_HPP
#define ULSP_ENGINE_EDIT_CLOSED_PLACES_HPP

#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::edit {

/// The way to the first name in the workspace-relative `path` that version control keeps its own
/// data under: `sub/.git` of `sub/.git/hooks`, and `.hg`, `.svn`, `.jj`. A worktree has a file of
/// that name. In any case, for many disks take `.GIT` for it. Empty: there is none.
std::string_view repository_data(std::string_view path) noexcept;

/// The same, or by what is there, for Windows has `GIT~1` for it too and a bare repository any
/// name:
/// `.` where the workspace itself is one. Not in a checkout that has its place in such a one.
std::string_view repository_of(const std::filesystem::path& root, std::string_view path);

/// Why nobody moves something from or to the workspace-relative `path`: it is in what version
/// control keeps (repository_of); or in a directory of another tool that no index ever sees. Empty:
/// they may.
std::string closed_place(const std::filesystem::path& root, std::string_view path);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_CLOSED_PLACES_HPP
