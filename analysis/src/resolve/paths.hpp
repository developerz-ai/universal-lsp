// Workspace-relative path arithmetic: `/` separators, no leading slash, the
// workspace root is "". Pure string functions — resolution never touches the
// filesystem; the file set it checks against is passed in.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PATHS_HPP

#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
class FileSet;

namespace paths {

/// "a/b/c.ts" -> "a/b"; "c.ts" -> "".
std::string_view dirname(std::string_view path) noexcept;
/// "a/b/c.ts" -> "c.ts".
std::string_view basename(std::string_view path) noexcept;
/// "a/b/c.test.ts" -> "c.test"; "Makefile" -> "Makefile".
std::string_view stem(std::string_view path) noexcept;
/// "a/b/c.ts" -> ".ts"; "" when none.
std::string_view extension(std::string_view path) noexcept;

/// `dir` + "/" + `rel`, with "." and ".." segments folded. nullopt when ".."
/// climbs above the workspace root (that import leaves the workspace).
std::optional<std::string> join(std::string_view dir, std::string_view rel);

/// `path` without its extension.
std::string_view without_extension(std::string_view path) noexcept;

/// A C/C++ header (`.h`, `.hpp`, `.inl`, ...): included, never a translation
/// unit of its own.
bool c_header(std::string_view path) noexcept;

/// Split a file path by `/` into its directory segments.
/// "a/b/c.ts" -> ["a", "b"]
std::vector<std::string> file_stems(std::string_view path);

/// Split an import spec by `.` into its path segments.
/// "foo.bar.baz" -> ["foo", "bar", "baz"]
std::vector<std::string> import_stems(std::string_view spec);

/// Find files matching a Zeitwerk-style constant (Ruby).
/// "Foo::Bar" -> "foo/bar.rb"
std::vector<FileId> zeitwerk_files(std::string_view constant, const FileSet& files);

} // namespace paths
} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PATHS_HPP
