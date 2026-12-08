// Atomic replacement of an installed binary, keeping the previous one for
// `ulsp self-update --rollback` (ADR 0016). At no instant does `target` hold a
// partial file: the new bytes are complete and synced before the rename.
#ifndef ULSP_ENGINE_UPDATE_REPLACE_HPP
#define ULSP_ENGINE_UPDATE_REPLACE_HPP

#include "engine/core/error.hpp"

#include <filesystem>
#include <string_view>
#include <variant>

namespace ulsp::update {

/// `.ulsp.previous` (`.ulsp.previous.exe` on Windows) beside `target`.
std::filesystem::path previous_path(const std::filesystem::path& target);

/// Installs `bytes` as `target` (mode 0755) and keeps the old `target` as
/// `previous_path(target)`. POSIX: hard link old → previous, rename new over
/// target, fsync the directory. Windows: rename the running image to previous,
/// then move the new one in, restoring on failure.
core::Result<std::monostate> replace_binary(const std::filesystem::path& target,
                                            std::string_view bytes);

/// Swaps `target` and its previous binary; a second rollback undoes the first.
core::Result<std::monostate> rollback_binary(const std::filesystem::path& target);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_REPLACE_HPP
