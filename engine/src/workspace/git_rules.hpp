// git's rules for all of a workspace: for its walk, and for who asks why that left something out.
#ifndef ULSP_ENGINE_WORKSPACE_GIT_RULES_HPP
#define ULSP_ENGINE_WORKSPACE_GIT_RULES_HPP

#include "engine/workspace/gitignore.hpp"
#include "engine/workspace/worktree.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::workspace::detail {

/// `root` relative to the git root, with a trailing '/'; "" where it is that, or in no repository.
std::string prefix_for(const std::filesystem::path& root, const std::optional<GitLayout>& git);

/// Whether `path` is a file of git's ignore rules, of whatever directory.
constexpr bool names_ignore_file(std::string_view path) noexcept {
    return path == ".gitignore" || path.ends_with("/.gitignore");
}

/// The layer in effect for the workspace's root, whose own `.gitignore` is not in it: that is a
/// directory's as any other. `tree` owns it.
const IgnoreLayer* layers_above(IgnoreTree& tree, const std::optional<GitLayout>& git,
                                const GitEnv& env, std::string_view prefix);

} // namespace ulsp::workspace::detail

#endif // ULSP_ENGINE_WORKSPACE_GIT_RULES_HPP
