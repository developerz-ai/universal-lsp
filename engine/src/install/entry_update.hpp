// Bringing the entries of an installed client up to what this version writes.
// Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_ENTRY_UPDATE_HPP
#define ULSP_ENGINE_SRC_INSTALL_ENTRY_UPDATE_HPP

#include "engine/install/installer.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::install {

/// What an update came to.
struct Updated {
    std::string report;
    /// An entry was replaced, or with a dry run would be.
    bool changed = false;
    /// The install it was to update never finished: nothing was done, and the report says so.
    bool unfinished = false;
};

/// Replaces each ulsp entry that `plan` writes differently now, where `dir`'s record
/// proves the entry is the one ulsp wrote; one the user changed is left and reported.
/// The caller holds the client's lock.
///
/// Each config is one transaction. The record names both the old and the new edit from
/// before the config changes until after (RecordEntry::previous), so an end at any
/// moment leaves one of the two and an uninstall that knows which. The saved original
/// is never touched. An update cut short between two configs is finished by the next.
core::Result<Updated> update_entries(const ClientPlan& plan, const std::filesystem::path& dir,
                                     const std::filesystem::path& recoveries, bool dry_run,
                                     const InstallObserver& at);

/// Settles an update of `client` that did not finish, in the record at `dir`: see
/// `settle_installs`. The caller holds the install lock.
core::Result<std::string> settle_entries(std::string_view client, const std::filesystem::path& dir,
                                         const std::filesystem::path& recoveries,
                                         const InstallObserver& at);

/// Whether `update_entries` would change anything. Reads only.
core::Result<bool> has_outdated_entry(const ClientPlan& plan, const std::filesystem::path& dir);

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_ENTRY_UPDATE_HPP
