// What the engine skips or treats lightly without being told: dependency and
// build directories, VCS and tool state, oversized files, generated code.
// Config `exclude` patterns stack on top of these, so `!build/` in
// `ulsp.toml` brings a default-excluded directory back (docs/engine/config.md).
#ifndef ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP
#define ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::workspace {

/// gitignore-syntax lines, matched at any depth below the workspace root.
std::span<const std::string_view> default_excludes() noexcept;

/// Exclude lines from a `.gitattributes` text: a pattern carrying
/// `linguist-vendored` or `linguist-generated` (set or `=true`) is excluded;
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
    file_only, // a file node: too large, minified or generated
    skip,      // over max_index_bytes
};

/// From size alone — cheap, before any read.
IndexDepth depth_for_size(std::uint64_t size) noexcept;

/// git's heuristic (`buffer_is_binary`): a NUL byte in the first 8000 bytes.
/// UTF-16 text reads as binary, as it does to git.
bool looks_binary(std::string_view contents) noexcept;

/// Minified or machine-generated: an `@generated` marker in the first 1 KiB
/// (the convention of Meta, protoc, and others), or mean line length over 300
/// bytes across the file (minified JS/CSS, bundled output).
bool looks_generated(std::string_view contents) noexcept;

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP
