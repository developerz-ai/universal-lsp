#ifndef ULSP_ENGINE_CACHE_MARKER_POSIX_HPP
#define ULSP_ENGINE_CACHE_MARKER_POSIX_HPP

#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <sys/stat.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::cache::detail {

struct MarkerHooks;

namespace marker_posix {

inline constexpr int dir_flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#if defined(O_PATH)
inline constexpr int search_flags = O_PATH | dir_flags;
#elif defined(O_SEARCH)
inline constexpr int search_flags = O_SEARCH | dir_flags;
#else
inline constexpr int search_flags = O_RDONLY | dir_flags;
#endif

[[noreturn]] void fail(std::string_view action, const std::filesystem::path& path);
struct stat directory_info(int directory, const std::filesystem::path& path);
int chmod_directory(int directory, mode_t mode);
/// Opens a directory this process has just made, though its umask may have
/// withheld some of the owner's access. Changes nothing: the mode is mended
/// through the descriptor. Invalid, with errno set, when it cannot be opened.
core::UniqueFd open_made_directory(int parent, const char* name);
/// `.ulsp` in the checkout, made at its final name and then given the owner's access that a umask
/// withheld; or the one somebody else made there meanwhile, as it is.
core::UniqueFd make_marker_directory(int checkout, const std::filesystem::path& path,
                                     const MarkerHooks& hooks);
bool protects_staging_names(int directory, const struct stat& info);
core::UniqueFd pin_private_staging(int directory, const std::string& folder,
                                   const std::filesystem::path& path);

#if defined(__linux__)
/// Whether an ACL of NFSv4, as the attribute `system.nfs4_acl` has it, lets nobody but the owner
/// change what is in the directory. False for one that does not decode.
bool only_owner_writes(std::string_view nfs4_acl);
/// The same of a directory on NFS; false when the server does not say.
bool only_owner_writes_nfs(int directory);
bool uses_vfs_directory_group(unsigned long filesystem_type);
std::string descriptor_path(int directory);
core::UniqueFd prepare_marker_directory(int checkout, const std::filesystem::path& root,
                                        const std::filesystem::path& index_cache,
                                        const MarkerHooks& hooks);
#endif

} // namespace marker_posix
} // namespace ulsp::cache::detail

#endif
