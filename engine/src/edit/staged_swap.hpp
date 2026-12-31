// What the platform halves of staged_write.hpp share.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP

#include "engine/core/error.hpp"
#include "engine/core/path_encoding.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

namespace ulsp::edit::detail {

namespace fs = std::filesystem;

[[noreturn]] inline void cannot(const std::string& what, const fs::path& path, int error,
                                const std::string& fix) {
    throw core::IoError("edit::atomic_write",
                        "cannot " + what + " " + core::path_to_utf8(path) + ": " +
                            std::system_category().message(error),
                        fix);
}

inline constexpr const char* space_fix = "check the directory is writable and the disk has space";
inline constexpr const char* replace_fix = "check the file is writable";
inline constexpr const char* writable_fix =
    "it is read-only: make it writable first, if it is to be edited";

/// Starts every staging directory's name, so that one a crash left behind is
/// recognised; engine/src/workspace/defaults.cpp keeps them out of the index.
inline constexpr const char* staging_prefix = ".ulsp-tmp-";

/// What Windows calls the file that is replaced, for as long as it is in the staging directory.
inline constexpr const char* replaced_name = "old";

/// Which file it is, on which disk, by whatever path it is reached. Windows has 128 bits for the
/// file, and ReFS, where a developer's drive may be, needs them.
using FileId = std::array<std::uint64_t, 3>;

enum class Swap : std::uint8_t {
    done,        // the target holds the staged file, and the stage the target's
    unsupported, // this filesystem cannot
    drifted,     // the target is no longer the kind of file it was
};

/// What came of giving a file another name.
enum class Link : std::uint8_t {
    made,
    taken,  // something has the name
    across, // it would be on another file system
    none,   // the file can have no other here: FAT, or somebody else's (fs.protected_hardlinks)
};

/// Which file it is, its size and when it was last written. Not what it holds:
/// a write time can be set back.
using Held = std::array<std::uint64_t, 5>;

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP
