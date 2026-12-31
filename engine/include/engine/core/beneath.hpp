// Reaching what a checkout names without leaving the checkout. A path of the
// index was a plain file below the root when it was listed; since then any
// directory on the way may have become a link to somewhere else (a branch
// switch, a package moved out and linked back). Everything the engine reads or
// writes on behalf of such a path goes through here.
//
// The root itself may be reached through links: the user named it.
#ifndef ULSP_ENGINE_CORE_BENEATH_HPP
#define ULSP_ENGINE_CORE_BENEATH_HPP

#include "engine/core/handles.hpp"

#include <filesystem>

namespace ulsp::core {

/// Whether every directory between `root` and the entry `relative` is a directory
/// itself: not missing, not a symlink or a junction. Says nothing of the entry.
bool stays_beneath(const std::filesystem::path& root, const std::filesystem::path& relative);

#if defined(_WIN32)
/// Whether what the handle `file` is open on stands below `root`, whatever its path led through
/// when it was opened: `stays_beneath` looks at a path before that, and somebody may put a link
/// there since. Also true where Windows does not say where an open file is.
bool opened_beneath(const std::filesystem::path& root, void* file);
#else
/// openat(2) of `relative` below the open directory `root`, following no link on
/// the way nor in the entry itself, in one step where the kernel can. Empty,
/// with errno set, when it cannot be opened: ELOOP or ENOTDIR for a link.
UniqueFd open_beneath(int root, const std::filesystem::path& relative, int flags) noexcept;
#endif

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_BENEATH_HPP
