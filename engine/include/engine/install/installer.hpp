// Applies a client plan, and reverses it exactly. `install` records each file's
// original bytes and the hash of what it wrote (`<state>/install/<client>/`);
// `uninstall` restores the original byte for byte when the file is still what
// install left, and otherwise removes only the ulsp entry, saying so.
#ifndef ULSP_ENGINE_INSTALL_INSTALLER_HPP
#define ULSP_ENGINE_INSTALL_INSTALLER_HPP

#include "engine/core/error.hpp"
#include "engine/install/clients.hpp"

#include <filesystem>
#include <string>

namespace ulsp::install {

/// Writes the plan's edits (or, with `dry_run`, returns their diffs and writes
/// nothing). Already installed is reported, not repeated. Returns the report.
core::Result<std::string> install_client(const ClientPlan& plan,
                                         const std::filesystem::path& records, bool dry_run);

/// Reverses `install_client`. Not installed is reported, not an error.
core::Result<std::string> uninstall_client(const ClientPlan& plan,
                                           const std::filesystem::path& records, bool dry_run);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_INSTALLER_HPP
