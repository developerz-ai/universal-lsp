#include "engine/workspace/gitignore.hpp"

namespace ulsp::workspace {
namespace {

/// git's trim_trailing_spaces: a backslash quotes the character after it, so
/// only a final run of spaces that no backslash quotes is dropped: `a\ ` keeps
/// its space, `a\\ ` (a quoted backslash, then a space) loses it.
std::string_view trim_trailing_spaces(std::string_view line) {
    std::size_t first_space = std::string_view::npos;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == ' ') {
            first_space = first_space == std::string_view::npos ? i : first_space;
            continue;
        }
        if (line[i] == '\\') {
            ++i;
            if (i == line.size()) {
                return line;
            }
        }
        first_space = std::string_view::npos;
    }
    return line.substr(0, first_space);
}

} // namespace

std::optional<PathPattern> PathPattern::parse(std::string_view line, std::string_view base) {
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    if (line.empty() || line.front() == '#') {
        return std::nullopt;
    }
    line = trim_trailing_spaces(line);
    PathPattern pattern;
    if (line.starts_with('!')) {
        pattern.negated_ = true;
        line.remove_prefix(1);
    }
    if (line.ends_with('/')) {
        pattern.dir_only_ = true;
        line.remove_suffix(1);
    }
    if (line.empty()) {
        return std::nullopt;
    }
    pattern.anchored_ = line.find('/') != std::string_view::npos;
    if (line.starts_with('/')) {
        line.remove_prefix(1);
    }
    pattern.base_ = std::string(base);
    pattern.glob_ = std::string(line);
    constexpr std::string_view special = "*?[]\\";
    const std::size_t first = line.find_first_of(special);
    pattern.head_ = std::string(line.substr(0, first));
    if (first == std::string_view::npos) {
        pattern.rest_ = Rest::literal;
        return pattern;
    }
    const std::size_t last = line.find_last_of(special);
    std::string_view tail = line.substr(last + 1);
    if (last == 0 && line[0] == '*' && tail.find('/') == std::string_view::npos) {
        pattern.rest_ = Rest::star;
    } else if (tail.starts_with('/')) {
        tail.remove_prefix(1); // "**/x" also matches "x": the slash is not in every match
    }
    pattern.tail_ = std::string(tail);
    return pattern;
}

} // namespace ulsp::workspace
