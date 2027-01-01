#include "engine/edit/closed_places.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/gitignore.hpp"
#include "workspace/read_text.hpp"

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

/// Whether the `HEAD` of `dir` is one of git's: a link into `refs/`, or a file that says where the
/// branch is, or which commit. One that is there and cannot be read may be.
bool has_head(const fs::path& dir) {
    std::error_code ignored; // what cannot be looked at, nobody moves a file into
    const auto kind = fs::symlink_status(dir / "HEAD", ignored).type();
    if (kind == fs::file_type::symlink) {
        return core::path_to_utf8(fs::read_symlink(dir / "HEAD", ignored)).starts_with("refs/");
    }
    if (kind != fs::file_type::regular) {
        return false;
    }
    const auto file = workspace::open_config_beneath(dir, "HEAD");
    if (!file) {
        return true;
    }
    auto text = file.value().view();
    constexpr std::string_view branch = "ref:";
    if (text.starts_with(branch)) {
        text.remove_prefix(branch.size());
        text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
        return text.starts_with("refs/");
    }
    constexpr std::size_t shortest_id = 40; // of SHA-1
    return text.size() >= shortest_id &&
           text.find_first_not_of("0123456789abcdefABCDEF") >= shortest_id;
}

/// As git finds out itself whether a directory is a repository.
bool is_repository(const fs::path& dir) {
    std::error_code ignored; // as above
    return has_head(dir) && fs::is_directory(dir / "objects", ignored) &&
           fs::is_directory(dir / "refs", ignored);
}

/// The way to the repository by any name that `path` is in, `.` for the root itself. A checkout in
/// it is no part of it: `git worktree add` in a bare repository puts one there, with a `.git`.
std::string_view bare_repository(const fs::path& root, std::string_view path) {
    std::string_view out = is_repository(root) ? "." : "";
    static_cast<void>(first_in(path, [&](std::string_view way, std::string_view /*name*/) {
        const auto dir = root / core::path_from_utf8(way);
        std::error_code ignored; // then it is in what is around it
        if (is_repository(dir)) {
            out = way;
        } else if (!out.empty() && fs::exists(fs::symlink_status(dir / ".git", ignored))) {
            out = {};
        }
        return false;
    }));
    return out;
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

std::string_view repository_of(const fs::path& root, std::string_view path) {
    const auto by_name = repository_data(path);
    return by_name.empty() ? bare_repository(root, path) : by_name;
}

std::string closed_place(const fs::path& root, std::string_view path) {
    auto closed = repository_of(root, path);
    if (!closed.empty()) {
        return (closed == "." ? "the workspace is a bare repository, and " + std::string(path)
                              : std::string(closed)) +
               " is version control's own: what is put there may be run by its next command, and "
               "what is taken away breaks it";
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
