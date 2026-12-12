#include "engine/workspace/worktree.hpp"

#include "engine/core/error.hpp"
#include "workspace/read_text.hpp"

#include <string>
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
        if (auto text = read_text_if_exists(path)) {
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
    if (layout.common_dir.filename() == ".git") {
        layout.base_checkout = layout.common_dir.parent_path();
    }
    return layout;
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
            return GitLayout{dir, dot_git, dot_git, std::nullopt};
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

} // namespace ulsp::workspace
