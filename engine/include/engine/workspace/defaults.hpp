// What the engine skips or treats lightly without being told: dependency and
// build directories, VCS and tool state, oversized files, generated code.
// Config `exclude` patterns stack on top of these, so `!build/` in
// `ulsp.toml` brings a default-excluded directory back (docs/engine/config.md).
#ifndef ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP
#define ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP

#include <cstdint>
#include <span>
#include <string_view>

namespace ulsp::workspace {

/// gitignore-syntax lines, matched at any depth below the workspace root.
std::span<const std::string_view> default_excludes() noexcept;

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

/// Minified or machine-generated: an `@generated` marker in the first 1 KiB
/// (the convention of Meta, protoc, and others), or mean line length over 300
/// bytes across the file (minified JS/CSS, bundled output).
bool looks_generated(std::string_view contents) noexcept;

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_DEFAULTS_HPP
