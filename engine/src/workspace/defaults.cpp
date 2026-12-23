#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace ulsp::workspace {
namespace {

constexpr std::array<std::string_view, 12> never = {
    ".git",         // a directory, or a worktree's `.git` file
    ".ulsp/",       // our own marker (ADR 0014)
    ".ulsp-tmp-*/", // an edit being staged, or left by a crash (edit/staged_file_*.hpp)
    ".codegraph/",  // codegraph's index, during shadow rollout
    ".hg/",         //
    ".svn/",        //
    ".jj/",         //
    // Each would be an "added" then a "removed" file.
    "*.swp", // Vim swap
    "*.swo", // Vim's second swap
    "*~",    // backup (Vim, Emacs, gedit)
    ".#*",   // Emacs lock
    "4913",  // Vim's "can I create a file here" probe
};

// Recursively watching these is what exhausts inotify limits.
constexpr std::array<std::string_view, 8> tools = {
    "node_modules/",     //
    "bower_components/", //
    "Pods/",             // CocoaPods
    "Carthage/",         //
    ".yarn/",            // Yarn Berry cache and PnP
    ".venv/",            //
    ".next/",            //
    "__pycache__/",      //
};

constexpr std::array<std::string_view, 10> guesses = {
    "vendor/",        //
    "third_party/",   //
    "external/",      // Bazel, CMake FetchContent-style checkouts; or a client of an external API
    "extern/",        //
    "deps/",          // Mix, vendored C deps; or an application's own dependency wiring
    "generated/",     //
    "__generated__/", // Relay, GraphQL codegen
    "dist/",          //
    "build/",         //
    "target/",        //
};

// Vendored code drowns the user's own in every ranking (QA round 1: this repo's
// top-PageRank symbols were third_party/asio). `[index] exclude = ["!third_party/"]`
// brings one back, ranked low (analysis::index::path_flags marks it vendored).
constexpr std::array<std::string_view, 4> copies = {"vendor/", "third_party/", "external/",
                                                    "extern/"};

constexpr std::size_t minified_mean_line = 300;
constexpr std::size_t binary_window = 8000;

} // namespace

std::span<const std::string_view> never_source() noexcept {
    return never;
}

std::span<const std::string_view> tool_names() noexcept {
    return tools;
}

std::span<const std::string_view> guessed_names() noexcept {
    return guesses;
}

std::span<const std::string_view> copy_names() noexcept {
    return copies;
}

std::vector<std::string> gitattributes_excludes(std::string_view text) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const auto eol = text.find('\n');
        std::string_view line = text.substr(0, eol);
        text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
        const auto words = [&line]() {
            std::vector<std::string_view> w;
            std::size_t i = 0;
            while (i < line.size()) {
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
                    ++i;
                }
                const auto start = i;
                while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
                    ++i;
                }
                if (i > start) {
                    w.push_back(line.substr(start, i - start));
                }
            }
            return w;
        }();
        // A comment, a blank line, a quoted pattern (rare; skipped) or a macro.
        if (words.size() < 2 || words[0].starts_with('#') || words[0].starts_with('"') ||
            words[0].starts_with('[')) {
            continue;
        }
        // "": excluded, "!": re-included, null: the line says nothing about it.
        const char* verdict = nullptr;
        for (std::size_t i = 1; i < words.size(); ++i) {
            for (const std::string_view attr : {"linguist-vendored", "linguist-generated"}) {
                const auto w = words[i];
                if (w == attr || (w.starts_with(attr) && w.substr(attr.size()) == "=true")) {
                    verdict = "";
                } else if ((w.starts_with('-') && w.substr(1) == attr) ||
                           (w.starts_with(attr) && w.substr(attr.size()) == "=false")) {
                    verdict = "!";
                }
            }
        }
        if (verdict != nullptr) {
            out.push_back(verdict + std::string(words[0]));
        }
    }
    return out;
}

IndexDepth depth_for_size(std::uint64_t size) noexcept {
    if (size <= max_parse_bytes) {
        return IndexDepth::parse;
    }
    return size <= max_index_bytes ? IndexDepth::file_only : IndexDepth::skip;
}

bool looks_binary(std::string_view contents) noexcept {
    return contents.substr(0, binary_window).find('\0') != std::string_view::npos;
}

bool looks_minified(std::string_view contents) noexcept {
    const auto newlines =
        static_cast<std::size_t>(std::count(contents.begin(), contents.end(), '\n'));
    return contents.size() / (newlines + 1) > minified_mean_line;
}

} // namespace ulsp::workspace
