// What the platform halves of staged_write.hpp share.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP

#include "engine/core/error.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

namespace ulsp::edit::detail {

namespace fs = std::filesystem;

[[noreturn]] inline void cannot(const std::string& what, const fs::path& path, int error,
                                const std::string& fix) {
    throw core::IoError(
        "edit::atomic_write",
        "cannot " + what + " " + path.string() + ": " + std::system_category().message(error), fix);
}

inline constexpr const char* space_fix = "check the directory is writable and the disk has space";
inline constexpr const char* replace_fix = "check the file is writable";

enum class Swap : std::uint8_t {
    done,        // the target holds the staged file, and the stage the target's
    unsupported, // this filesystem cannot
    drifted,     // the target is no longer the kind of file it was
};

/// The file a swap took out.
struct Displaced {
    std::string text;
    /// The same kind of file, under the same access rules, as was staged for.
    bool same_access;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_SWAP_HPP
