#include "engine/edit/closed_places.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/gitignore.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <system_error>

namespace ulsp::edit {
namespace {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 4> kRepositories{".git", ".hg", ".svn", ".jj"};

constexpr char low(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Calls `is(way, name)` for each name in `path` with the way to it, the outermost first, until one
/// is. Empty: none is.
template <class Is>
std::string_view first_in(std::string_view path, const Is& is) {
    for (std::size_t begin = 0; begin < path.size();) {
        const auto end = std::min(path.find('/', begin), path.size());
        if (is(path.substr(0, end), path.substr(begin, end - begin))) {
            return path.substr(0, end);
        }
        begin = end + 1;
    }
    return {};
}

/// As git finds out itself whether a directory is a repository.
bool is_repository(const fs::path& dir) {
    std::error_code ignored; // what cannot be looked at, nobody moves a file into
    return fs::exists(fs::symlink_status(dir / "HEAD", ignored)) &&
           fs::is_directory(dir / "objects", ignored) && fs::is_directory(dir / "refs", ignored);
}

const workspace::IgnoreRules& never_source() {
    static const auto rules = [] {
        workspace::IgnoreRules out;
        for (const auto line : workspace::never_source()) {
            if (auto pattern = workspace::PathPattern::parse(line, "")) {
                out.add(*std::move(pattern));
            }
        }
        return out;
    }();
    return rules;
}

} // namespace

std::string_view repository_data(std::string_view path) noexcept {
    return first_in(path, [](std::string_view /*way*/, std::string_view name) {
        return std::ranges::any_of(kRepositories, [&](std::string_view each) {
            return std::ranges::equal(name, each, {}, low);
        });
    });
}

std::string closed_place(const fs::path& root, std::string_view path) {
    auto closed = repository_data(path);
    if (closed.empty()) {
        closed = first_in(path, [&](std::string_view way, std::string_view /*name*/) {
            return is_repository(root / core::path_from_utf8(way));
        });
    }
    if (!closed.empty()) {
        return std::string(closed) + " is version control's own: what is put there may be run by "
                                     "its next command, and what is taken away breaks it";
    }
    std::string lower(path);
    std::ranges::transform(lower, lower.begin(), low);
    closed = first_in(lower, [](std::string_view way, std::string_view /*name*/) {
        return never_source().match(way, true) == true;
    });
    return closed.empty() ? std::string{}
                          : std::string(path.substr(0, closed.size())) +
                                " is some tool's own and never source, so no index sees what is "
                                "in it";
}

} // namespace ulsp::edit
