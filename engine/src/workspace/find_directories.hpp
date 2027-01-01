// What stands beside the files of the index and is never in it: a walk of its directories alone,
// for who needs no file and no stat of one.
#ifndef ULSP_ENGINE_SRC_WORKSPACE_FIND_DIRECTORIES_HPP
#define ULSP_ENGINE_SRC_WORKSPACE_FIND_DIRECTORIES_HPP

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::workspace {

/// The directories called as `wanted` says that stand in one which the index enters,
/// workspace-relative and without a '/' behind. Which those are says Config::verdict, as the walk
/// (engine/workspace/walker.hpp) has it, by the rules as they are on the disk now; where
/// `ulsp.toml` is broken, git and the names alone. Of a directory that cannot be listed, none. It
/// stops early where `expired` says so. `root` is a workspace's, with no link in it: what git
/// tracks is not found below another spelling.
std::vector<std::string> find_directories(const std::filesystem::path& root,
                                          const std::function<bool(std::string_view)>& wanted,
                                          const std::function<bool()>& expired = {});

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_SRC_WORKSPACE_FIND_DIRECTORIES_HPP
