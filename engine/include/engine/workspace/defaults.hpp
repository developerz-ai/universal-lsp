// What the engine skips or treats lightly without being told: VCS and tool state,
// dependency and build directories, oversized files, minified code.
//
// A directory's name is a guess about what it holds; what git tracks is a fact (ADR
// 0031). So the names come in lists: a tool's own, which nobody writes in by hand
// whoever committed it, and words that say "dependency" or "build output" until git
// tracks a file there. `Config::verdict` applies them, under what `ulsp.toml` asks for.
#ifndef ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP
#define ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::workspace {

// Each a list of gitignore-syntax lines, matched at any depth below the workspace root.

/// Never source, whatever git tracks: version control's and tools' own state, and
/// what an editor leaves beside a file while it is open or being saved.
std::span<const std::string_view> never_source() noexcept;

/// Directories a package manager or another tool fills, under a name of its own. Left
/// out even when they are committed, and then reported.
std::span<const std::string_view> tool_names() noexcept;

/// Words for build output, generated code and dependencies that people use for their
/// own code too: left out while git tracks no file in the directory.
std::span<const std::string_view> guessed_names() noexcept;

/// Of those, the ones that hold copies of other projects by convention. A committed one
/// of more than `max_copied_files` is left out, and reported.
std::span<const std::string_view> copy_names() noexcept;

/// What speaks against indexing such a copy grows with it: a watch per directory, of as
/// few as 8192, and rankings full of somebody else's code. Below this neither is there,
/// and the ones that small are written by hand as often as not (ADR 0031).
inline constexpr std::size_t max_copied_files = 200;

/// Exclude lines from a `.gitattributes` text: a pattern carrying
/// `linguist-vendored` or `linguist-generated` (set or `=true`) is left out;
/// one that unsets them (`-linguist-vendored`, `=false`) is re-included with
/// `!`. In file order, so the last match wins as in git. Read as text — the
/// engine never runs git.
std::vector<std::string> gitattributes_excludes(std::string_view text);

/// Files up to this size are parsed.
inline constexpr std::uint64_t max_parse_bytes = std::uint64_t{1} << 20;
/// Larger than `max_parse_bytes`, up to this: a file node only, never parsed.
/// Larger still: not indexed and not hashed at all.
inline constexpr std::uint64_t max_index_bytes = std::uint64_t{4} << 20;

enum class IndexDepth : std::uint8_t {
    parse,     // full extraction
    file_only, // a file node: too large
    skip,      // over max_index_bytes
};

/// From size alone — cheap, before any read.
IndexDepth depth_for_size(std::uint64_t size) noexcept;

/// git's heuristic (`buffer_is_binary`): a NUL byte in the first 8000 bytes.
/// UTF-16 text reads as binary, as it does to git.
bool looks_binary(std::string_view contents) noexcept;

/// Mean line length over 300 bytes across the file (minified JS/CSS, bundled output).
/// An `@generated` banner alone is no such thing: that code calls and is called.
bool looks_minified(std::string_view contents) noexcept;

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP
