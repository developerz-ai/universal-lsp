// Applies a client plan, and reverses it. The rule for uninstall: never delete
// or change bytes it cannot prove install wrote. In doubt it leaves the config,
// says so, and tells the user what to do.
//
// `<state>/install/<client>/` holds each file's original bytes and record.json,
// which moves every config through three states:
//
//   planned    Saved before anything else: whether the config existed, the
//              digests of the planned file and of the ulsp entry in it.
//              Nothing was published. Uninstall leaves the config alone.
//   journaled  Saved just before publication, with the new contents staged
//              beside the config: the staged file's identity and its directory.
//              Uninstall settles it. The edit was published if the config still
//              is that file, or if the staged file has left its directory (only
//              publication takes it). Otherwise it was not, or nothing can
//              tell: as planned. A refused publication goes back to planned
//              before its staging directory is removed.
//   applied    Saved just after publication: install wrote this edit.
//
// For a published edit, uninstall
//   - deletes the config only if install created it, it still is the very file
//     install published, and it holds the same bytes;
//   - restores the original if the config existed and holds the published bytes;
//   - else removes only the ulsp entry, if that still is the recorded one;
//   - else changes nothing, and names the entry to remove by hand.
//
// A file is the very one recorded only by an identity no later file can have: on
// a filesystem without creation times there is none, and the config loses its
// entry only. A directory is removed when the record shows that install made it,
// it still is that one, and it is empty. Install records it right after making
// it, so an end in between leaves an empty directory.
//
// Installing again updates, in place, each entry this version writes differently. It
// asks for the evidence uninstall does, and leaves an entry the user changed. Until
// the new entry is confirmed the record also holds the old edit's digests and identity
// (`previous`): the config holds the new edit if that was published, by the rules
// above, and the old one otherwise. The saved original stays the one from before the
// first install. An update keeps the rest of a config byte for byte; when the user
// changed the rest, the config is not taken for install's own afterwards either.
//
// Staging directories carry the install's random id in their name, so uninstall
// clears what an interruption left, and a captured config goes back to its name
// or to `<state>/recoveries/`. Without a record nothing is changed. A v0.2
// record has no state and no identity: it counts as applied, and the recorded
// bytes are the only evidence asked for. The steps survive the end of the
// process, not a power cut: nothing is synced to disk.
#ifndef ULSP_ENGINE_INSTALL_INSTALLER_HPP
#define ULSP_ENGINE_INSTALL_INSTALLER_HPP

#include "engine/core/error.hpp"
#include "engine/install/clients.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::install {

/// The points between two durable steps. Uninstall reports opened, staged,
/// captured, published and settled.
enum class InstallStep : std::uint8_t {
    opened,    // the config is open, not read yet
    recorded,  // record.json holds the plan
    saved,     // every original is saved
    staged,    // the new contents wait in a staging directory beside the config
    journaled, // record.json names them: from here they may be published
    captured,  // the config it replaces is the one expected; one it removes was moved away
    published, // the config's name holds the new contents
    confirmed, // record.json says so
    settled,   // the staging directory is gone
};

/// Called at each step with the config concerned. Tests act there as another
/// process, or end this one; the commands pass none.
using InstallObserver = std::function<void(InstallStep, const std::filesystem::path&)>;

/// Writes the plan's edits (or, with `dry_run`, returns their diffs and writes
/// nothing). Already installed: updates what this version writes differently.
/// Returns the report.
core::Result<std::string> install_client(const ClientPlan& plan,
                                         const std::filesystem::path& records, bool dry_run,
                                         const InstallObserver& at = {});

/// `plan_client` for an install. Without `hooks`, Claude Code's hook is the plan's
/// `if_recorded`: `install_client` writes it when the record, read under the install
/// lock, holds it, so a plain `install` over it updates the hook rather than losing
/// sight of it.
core::Result<ClientPlan> plan_install(std::string_view client, const Environment& env,
                                      const LaunchCommand& launch, bool hooks);

/// The clients with an install record.
std::vector<std::string> installed_clients(const std::filesystem::path& records);

/// Those of them with an entry that `install_client` would update. Reads only; a
/// client whose files cannot be read is not listed.
std::vector<std::string> outdated_clients(const Environment& env, const LaunchCommand& launch,
                                          const std::filesystem::path& records);

/// Settles what an interrupted update of each installed client left pending: the
/// record names the one generation each config holds, with no `previous` and no
/// journal, as an older ulsp reads it. Run before the binary is rolled back. Returns
/// the report; an install that did not finish is named, not an error.
core::Result<std::string> settle_installs(const std::filesystem::path& records,
                                          const InstallObserver& at = {});

/// Reverses `install_client`. Not installed is reported, not an error.
core::Result<std::string> uninstall_client(const ClientPlan& plan,
                                           const std::filesystem::path& records, bool dry_run,
                                           const InstallObserver& at = {});

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_INSTALLER_HPP
