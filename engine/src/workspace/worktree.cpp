#include "engine/workspace/worktree.hpp"

#include "engine/core/error.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::workspace {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view seam = "workspace::find_git_layout";

[[noreturn]] void bad_metadata(const fs::path& path) {
    throw core::ConfigError(std::string(seam), "cannot read metadata from '" + path.string() + "'",
                            "run `git worktree repair` from the main checkout");
}

std::string read_worktree_text(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) {
        bad_metadata(path);
    }
    try {
        if (auto text = read_config_if_exists(path)) {
            return std::move(*text);
        }
    } catch (const core::Error& failure) {
        if (failure.code() != core::ErrorCode::io) {
            throw;
        }
    }
    bad_metadata(path);
}

std::string trim(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
    }
    return text;
}

fs::path resolve(const fs::path& against, const std::string& target) {
    const fs::path p(target);
    std::error_code ec;
    const fs::path joined = p.is_absolute() ? p : against / p;
    fs::path canonical = fs::weakly_canonical(joined, ec);
    return ec ? joined.lexically_normal() : canonical;
}

GitLayout layout_from_file(const fs::path& work_root, const fs::path& dot_git) {
    const std::string text = trim(read_worktree_text(dot_git));
    constexpr std::string_view prefix = "gitdir:";
    if (!text.starts_with(prefix)) {
        throw core::ConfigError(std::string(seam),
                                "'" + dot_git.string() + "' is a file but does not start with '" +
                                    std::string(prefix) + "'",
                                "repair it with `git worktree repair`, or delete it if the "
                                "directory is not a git work tree");
    }
    std::string target = text.substr(prefix.size());
    target.erase(0, target.find_first_not_of(" \t"));
    GitLayout layout;
    layout.work_root = work_root;
    layout.git_dir = resolve(work_root, target);
    std::error_code ec;
    if (!fs::is_directory(layout.git_dir, ec)) {
        throw core::ConfigError(std::string(seam),
                                "'" + dot_git.string() + "' points at '" + layout.git_dir.string() +
                                    "', which is not a directory",
                                "the main repository moved or was pruned; run `git worktree "
                                "repair` from the main checkout");
    }
    const fs::path commondir_file = layout.git_dir / "commondir";
    const auto common_status = fs::symlink_status(commondir_file, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        bad_metadata(commondir_file);
    }
    if (!fs::exists(common_status)) {
        layout.common_dir = layout.git_dir; // a submodule: its own repository
        return layout;
    }
    const auto common_target = trim(read_worktree_text(commondir_file));
    if (common_target.empty()) {
        bad_metadata(commondir_file);
    }
    layout.common_dir = resolve(layout.git_dir, common_target);
    return layout;
}

/// The first line of a file of the repository that may be missing or half-written.
/// "" then: what reads it only looks for a better start than none.
std::string first_line(const fs::path& path) {
    try {
        const std::string text = read_config_if_exists(path).value_or("");
        return trim(text.substr(0, text.find('\n')));
    } catch (const core::Error&) {
        return {};
    }
}

bool is_commit(std::string_view text) {
    return (text.size() == 40 || text.size() == 64) &&
           text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

/// The commit of `ref` in `packed-refs`: "<commit> <ref>" per line.
std::string packed_commit(const fs::path& common_dir, std::string_view ref) {
    std::string text;
    try {
        text = read_config_if_exists(common_dir / "packed-refs").value_or("");
    } catch (const core::Error&) {
        return {};
    }
    const std::string end = " " + std::string(ref) + "\n";
    const std::size_t at = text.find(end);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t line = text.rfind('\n', at);
    const std::size_t begin = line == std::string::npos ? 0 : line + 1;
    return text.substr(begin, at - begin);
}

} // namespace

std::optional<GitLayout> find_git_layout(const std::filesystem::path& start) {
    std::error_code ec;
    fs::path dir = fs::weakly_canonical(start, ec);
    if (ec) {
        dir = start;
    }
    for (;;) {
        const fs::path dot_git = dir / ".git";
        const fs::file_status status = fs::symlink_status(dot_git, ec);
        if (fs::is_directory(status)) {
            return GitLayout{dir, dot_git, dot_git};
        }
        if (fs::is_regular_file(status)) {
            return layout_from_file(dir, dot_git);
        }
        if (!dir.has_parent_path() || dir.parent_path() == dir) {
            return std::nullopt;
        }
        dir = dir.parent_path();
    }
}

std::string head_commit(const fs::path& git_dir, const fs::path& common_dir) {
    const std::string head = first_line(git_dir / "HEAD");
    constexpr std::string_view symbolic = "ref: ";
    if (!head.starts_with(symbolic)) {
        return is_commit(head) ? head : std::string();
    }
    const std::string ref = head.substr(symbolic.size());
    if (!ref.starts_with("refs/") || ref.find("..") != std::string::npos) {
        return {}; // git writes no such name, and it would leave the repository
    }
    const std::string loose = first_line(common_dir / ref);
    const std::string commit = is_commit(loose) ? loose : packed_commit(common_dir, ref);
    return is_commit(commit) ? commit : std::string();
}

std::vector<Checkout> other_checkouts(const GitLayout& layout) {
    std::vector<Checkout> out;
    const auto add = [&](const fs::path& root, const fs::path& git_dir, bool main) {
        std::error_code ec;
        const fs::path real = fs::canonical(root, ec);
        if (ec || real == layout.work_root) {
            return;
        }
        try {
            // Its `.git` has to lead back here: git lists a worktree until it is pruned.
            const auto found = find_git_layout(real);
            if (found && found->work_root == real && fs::equivalent(found->git_dir, git_dir, ec) &&
                !ec) {
                out.push_back({real, head_commit(git_dir, layout.common_dir), main});
            }
        } catch (const core::ConfigError&) {
            return; // broken, so nobody's index
        }
    };
    if (layout.common_dir.filename() == ".git") {
        add(layout.common_dir.parent_path(), layout.common_dir, true);
    }
    std::vector<fs::path> linked;
    std::error_code ec;
    for (fs::directory_iterator it(layout.common_dir / "worktrees", ec), end; !ec && it != end;
         it.increment(ec)) {
        linked.push_back(it->path());
    }
    std::ranges::sort(linked);
    for (const fs::path& git_dir : linked) {
        if (const std::string dot_git = first_line(git_dir / "gitdir"); !dot_git.empty()) {
            add(resolve(git_dir, dot_git).parent_path(), git_dir, false);
        }
    }
    return out;
}

} // namespace ulsp::workspace
