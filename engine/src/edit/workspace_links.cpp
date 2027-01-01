#include "edit/workspace_links.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"

#include <algorithm>
#include <cstddef>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::edit::detail {
namespace {

namespace fs = std::filesystem;

/// The path that a link in the directory `at` says by `target`, without a `..`. That goes up from
/// where the link before it leads to, and not from the link: `pivot/../clock.ts` is in sub/ where
/// `pivot` leads to sub/inner. `ec`: what is on the way is not there, or cannot be read.
fs::path without_ways_back(fs::path at, const fs::path& target, const fs::path& root,
                           std::error_code& ec) {
    if (target.is_absolute()) {
        at = target.root_path();
    }
    for (const auto& part : target.relative_path()) {
        if (part.empty() || part == ".") {
            continue;
        }
        if (part != "..") {
            at /= part;
            continue;
        }
        if (!fs::is_directory(at, ec)) { // nothing is above what is not there
            ec = ec ? ec : std::make_error_code(std::errc::no_such_file_or_directory);
            return {};
        }
        if (fs::is_symlink(at, ec)) {
            at = fs::canonical(at, ec);
            const auto real_root = ec ? fs::path{} : fs::canonical(root, ec);
            if (ec) {
                return {};
            }
            const auto below = at.lexically_relative(real_root);
            if (!below.empty() && *below.begin() != "..") {
                at = below == "." ? root : root / below; // as the rest of the workspace is said
            }
        }
        at = at.parent_path();
    }
    return at.lexically_normal();
}

/// Adds to `out` what `entry`, somewhere below `root`, is. True: a directory to look into.
bool read_entry(const fs::directory_entry& entry, const fs::path& root, WorkspaceLinks& out) {
    std::error_code ec;
    const auto kind = entry.symlink_status(ec).type();
    if (kind == fs::file_type::none) {
        out.unread = true; // it is there, and what it is cannot be asked
        return false;
    }
    if (kind == fs::file_type::directory) {
        const auto name = core::path_to_utf8(entry.path().filename());
        if (is_staging(entry.path().filename())) {
            out.stagings.push_back(core::path_to_utf8(entry.path().lexically_relative(root)));
            return false;
        }
        return name != ".git" && name != "node_modules";
    }
    if (kind != fs::file_type::symlink) {
        return false;
    }
    const auto target = fs::read_symlink(entry.path(), ec);
    const auto leads = ec ? fs::path{}
                          : without_ways_back(entry.path().parent_path(), target, root, ec)
                                .lexically_relative(root);
    if (ec) {
        out.unread = out.unread || ec != std::errc::no_such_file_or_directory;
        return false;
    }
    auto to = core::path_to_utf8(leads);
    while (to.ends_with('/')) { // `../common/`
        to.pop_back();
    }
    if (!to.empty() && to != ".." && !to.starts_with("../")) {
        out.all.push_back({core::path_to_utf8(entry.path().lexically_relative(root)),
                           to == "." ? std::string{} : std::move(to), core::path_to_utf8(target)});
    }
    return false;
}

} // namespace

WorkspaceLinks read_links(const fs::path& root, const std::function<bool()>& expired) {
    WorkspaceLinks out;
    std::vector<fs::path> directories{root};
    while (!directories.empty()) {
        const auto directory = std::move(directories.back());
        directories.pop_back();
        std::error_code ec; // of this one: those beside it are read all the same
        for (fs::directory_iterator each(directory, ec), end; !ec && each != end;
             each.increment(ec)) {
            if (expired && expired()) {
                out.unread = true;
                return out;
            }
            if (read_entry(*each, root, out)) {
                directories.push_back(each->path());
            }
        }
        // One that is gone since it was listed has no link.
        out.unread = out.unread || (ec && ec != std::errc::no_such_file_or_directory);
    }
    return out;
}

std::optional<std::string> behind_link(const std::vector<WorkspaceLink>& links, std::string path) {
    constexpr std::size_t deepest = 8; // of links that lead to links, which may go round
    bool through = false;
    for (std::size_t followed = 0; followed <= deepest; ++followed) {
        const auto link = std::ranges::find_if(links, [&](const WorkspaceLink& each) {
            return path.starts_with(each.path) &&
                   (path.size() == each.path.size() || path[each.path.size()] == '/');
        });
        if (link == links.end()) {
            return through ? std::optional(std::move(path)) : std::nullopt;
        }
        auto rest = path.substr(link->path.size());
        path = link->to.empty() && !rest.empty() ? rest.substr(1) : link->to + rest;
        through = true;
    }
    return std::nullopt;
}

} // namespace ulsp::edit::detail
