// libFuzzer: arbitrary bytes -> the gitignore parser and matcher
// (engine/workspace/gitignore.hpp), which read files the engine did not write.
// The input is an ignore file, a NUL, then a path. A finding is a crash, a
// sanitizer report, a hang (a pattern that backtracks exponentially stalls the
// first walk), or a broken invariant.
#include "engine/workspace/gitignore.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

namespace {

using ulsp::workspace::IgnoreLayer;
using ulsp::workspace::IgnoreRules;

void require(bool holds) {
    if (!holds) {
        std::abort();
    }
}

std::string escaped(std::string_view path) {
    std::string out;
    for (const char c : path) {
        out += '\\';
        out += c;
    }
    return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view bytes(reinterpret_cast<const char*>(data), size);
    const std::size_t split = bytes.find('\0');
    if (split == std::string_view::npos) {
        return 0;
    }
    const std::string_view rules = bytes.substr(0, split);
    const std::string_view path = bytes.substr(split + 1);

    const IgnoreLayer layer{nullptr, IgnoreRules::parse(rules, "")};
    const bool ignored = layer.ignored_path(path, false);

    // A file under an ignored directory is ignored, whatever re-includes it.
    for (std::size_t slash = path.find('/'); slash != std::string_view::npos;
         slash = path.find('/', slash + 1)) {
        if (layer.verdict(path.substr(0, slash), true).value_or(false)) {
            require(ignored);
        }
    }
    // Line endings do not change an answer.
    if (rules.find('\r') == std::string_view::npos) {
        std::string crlf;
        for (const char c : rules) {
            crlf += c == '\n' ? "\r\n" : std::string(1, c);
        }
        const IgnoreLayer windows{nullptr, IgnoreRules::parse(crlf, "")};
        require(windows.ignored_path(path, false) == ignored);
    }
    require(ulsp::workspace::wildmatch(escaped(path), path));
    require(ulsp::workspace::wildmatch("**", path));
    // The rest of what reads a repository's own git files.
    static_cast<void>(ulsp::workspace::git_config_value(rules, "core", "excludesfile"));
    return 0;
}
