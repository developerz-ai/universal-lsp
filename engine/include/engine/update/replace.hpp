// Atomic replacement of an installed binary, keeping the previous one for
// `ulsp update --rollback` (ADR 0016). At no instant does `target` hold a
// partial file: the new bytes are complete and synced before the rename.
#ifndef ULSP_ENGINE_UPDATE_REPLACE_HPP
#define ULSP_ENGINE_UPDATE_REPLACE_HPP

#include "engine/core/error.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace ulsp::update {

/// `.ulsp.previous` (`.ulsp.previous.exe` on Windows) beside `target`.
std::filesystem::path previous_path(const std::filesystem::path& target);

/// The command that does by hand what `ulsp update --rollback` does, for when the binary
/// that would do it is the one that does not start.
std::string put_back_by_hand(const std::filesystem::path& target);

/// Says whether the new binary, complete and executable beside `target`, may replace it.
using Accept = std::function<core::Result<std::monostate>(const std::filesystem::path& staged)>;

/// Installs `bytes` as `target` (mode 0755) if `accept` takes them, and keeps the old
/// `target` as `previous_path(target)`; refused, both are as they were. POSIX: hard link old →
/// previous, rename new over target, fsync the directory. Windows: rename the running image to
/// previous, then move the new one in, restoring on failure. `target_move_error` reports
/// only the native Windows error from moving `target` aside if stage cleanup succeeds.
core::Result<std::monostate> replace_binary(const std::filesystem::path& target,
                                            std::string_view bytes, const Accept& accept,
                                            std::error_code* target_move_error = nullptr);

/// Swaps `target` and its previous binary, if `accept` takes that one; a second rollback
/// undoes the first.
core::Result<std::monostate> rollback_binary(const std::filesystem::path& target,
                                             const Accept& accept);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_REPLACE_HPP
