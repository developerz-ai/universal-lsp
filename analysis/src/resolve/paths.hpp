// Workspace-relative path arithmetic: `/` separators, no leading slash, the
// workspace root is "". Pure string functions — resolution never touches the
// filesystem; the file set it checks against is passed in.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PATHS_HPP

#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve::paths {

/// "a/b/c.ts" -> "a/b"; "c.ts" -> "".
std::string_view dirname(std::string_view path) noexcept;
/// "a/b/c.ts" -> "c.ts".
std::string_view basename(std::string_view path) noexcept;
/// "a/b/c.test.ts" -> "c.test"; "Makefile" -> "Makefile".
std::string_view stem(std::string_view path) noexcept;
/// "a/b/c.ts" -> ".ts"; "" when none.
std::string_view extension(std::string_view path) noexcept;

/// `path` is below `dir`, at any depth; the workspace root has them all.
bool within(std::string_view path, std::string_view dir) noexcept;

/// `dir` + "/" + `rel`, with "." and ".." segments folded. nullopt when ".."
/// climbs above the workspace root (that import leaves the workspace).
std::optional<std::string> join(std::string_view dir, std::string_view rel);

/// `path` without its extension.
std::string_view without_extension(std::string_view path) noexcept;

/// A C/C++ header (`.h`, `.hpp`, `.inl`, ...): included, never a translation
/// unit of its own.
bool c_header(std::string_view path) noexcept;

} // namespace ulsp::analysis::resolve::paths

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PATHS_HPP
