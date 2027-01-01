// What the platform halves of staged_write.hpp share.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP

#include "engine/core/beneath.hpp"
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
inline constexpr const char* way_fix = "check that it is there, and is reached from the "
                                       "workspace's root by directories, not by a link";

/// For a disk that renames nothing without taking what has the name, and gives no second name
/// either: exFAT on macOS, some mounts. What comes there between a look and the rename would be
/// lost, so nothing is done.
[[noreturn]] inline void cannot_keep(const fs::path& path) {
    throw core::IoError("edit::atomic_write",
                        core::path_to_utf8(path) +
                            " cannot be given its name for certain: this disk can neither rename a "
                            "file without replacing another nor give it a second name, and what is "
                            "saved there meanwhile would be lost",
                        "do it by hand while nothing else writes there (`git mv`, then edit what "
                        "names the file), or on another disk");
}

/// For a disk that can neither swap two names in one step nor give a file a second one, as exFAT:
/// what is saved between the last look and a rename over it would be lost, so nothing is written.
[[noreturn]] inline void cannot_swap(const fs::path& path) {
    throw core::IoError(
        "edit::atomic_write",
        core::path_to_utf8(path) +
            " cannot be written for certain: this disk can neither swap two files in one step "
            "nor give one a second name, and what is saved there meanwhile would be lost",
        "write it by hand while nothing else writes there, or on another disk");
}

/// Throws IoError where `path` is not reached from `root` by directories alone; an empty `root`
/// asks nothing.
inline void require_beneath(const fs::path& root, const fs::path& path) {
    if (!root.empty() && !core::stays_beneath(root, path.lexically_relative(root))) {
        throw core::IoError("edit::atomic_write",
                            core::path_to_utf8(path) + " is reached through a link by now",
                            way_fix);
    }
}

/// Starts every staging directory's name, so that one a crash left behind is
/// recognised; engine/src/workspace/defaults.cpp keeps them out of the index.
inline constexpr const char* staging_prefix = ".ulsp-tmp-";

/// What the text that is to be written is called in a staging directory while the file that it
/// replaces may be there too: always on Windows, which calls that one by the second name, and
/// elsewhere where the disk has no swap (swap_by_link). Else each has the name of the file itself
/// there. A file of a workspace may be called `new`.
#if defined(_WIN32)
inline constexpr const char* staged_name = "new";
#else
inline constexpr const char* staged_name = ".ulsp-tmp-new";
#endif
inline constexpr const char* replaced_name = "old";

/// What a text is called there while it is written. It gets the other name once it is whole, so a
/// later call that finds this one has something that nobody but us ever had, and what has the other
/// name is never taken for a part of a text. No file of a workspace is called so. Windows has no
/// room for more in the path, and needs none.
#if defined(_WIN32)
inline constexpr const char* unfinished_name = "tmp";
#else
inline constexpr const char* unfinished_name = ".ulsp-tmp-unfinished";
#endif

/// Which file it is, on which disk, by whatever path it is reached. Windows has 128 bits for the
/// file, and ReFS, where a developer's drive may be, needs them.
using FileId = std::array<std::uint64_t, 3>;

enum class Swap : std::uint8_t {
    done,        // the target holds the staged file, and the stage the target's
    unsupported, // this filesystem cannot
    drifted,     // the target is no longer the file it was, or not of its kind
};

/// Whom a new directory lets in: as any that is made there, or this account alone.
enum class Made : std::uint8_t { as_any_other, own };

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
