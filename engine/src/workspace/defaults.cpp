#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace ulsp::workspace {
namespace {

// Dependency trees, build output and tool state: never source the user wrote,
// and recursively watching them is what exhausts inotify limits.
constexpr std::array<std::string_view, 14> excludes = {
    ".git",          // a directory, or a worktree's `.git` file
    ".ulsp/",        // our own marker (ADR 0014)
    ".codegraph/",   // codegraph's index, during shadow rollout
    "node_modules/", //
    "vendor/",       //
    "dist/",         //
    "build/",        //
    "target/",       //
    ".venv/",        //
    "Pods/",         //
    ".next/",        //
    "__pycache__/",  //
    ".hg/",          //
    ".svn/",         //
};

constexpr std::size_t generated_banner_window = 1024;
constexpr std::size_t minified_mean_line = 300;

} // namespace

std::span<const std::string_view> default_excludes() noexcept {
    return excludes;
}

IndexDepth depth_for_size(std::uint64_t size) noexcept {
    if (size <= max_parse_bytes) {
        return IndexDepth::parse;
    }
    return size <= max_index_bytes ? IndexDepth::file_only : IndexDepth::skip;
}

bool looks_generated(std::string_view contents) noexcept {
    if (contents.substr(0, generated_banner_window).find("@generated") != std::string_view::npos) {
        return true;
    }
    const auto newlines =
        static_cast<std::size_t>(std::count(contents.begin(), contents.end(), '\n'));
    return contents.size() / (newlines + 1) > minified_mean_line;
}

} // namespace ulsp::workspace
