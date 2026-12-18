// The steps install, its update and uninstall share: the durable record, one config's
// publication, and what proves which edit a config holds. Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_INSTALL_STEPS_HPP
#define ULSP_ENGINE_SRC_INSTALL_INSTALL_STEPS_HPP

#include "config_file.hpp"
#include "engine/install/installer.hpp"
#include "install_record.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ulsp::install {

core::IoError io_error(const std::filesystem::path& path, const std::string& problem);

void notify(const InstallObserver& at, InstallStep step, const std::filesystem::path& file);

core::Result<std::optional<ConfigFile>> open_config(const std::filesystem::path& file,
                                                    const InstallObserver& at);

/// `open_config`; a config that is gone is first put back from a capture an
/// interrupted edit left, which `report` then says. `index`: the entry's in its record.
core::Result<std::optional<ConfigFile>> open_or_recover(const RecordEntry& entry, std::size_t index,
                                                        const std::filesystem::path& dir,
                                                        std::string& report,
                                                        const InstallObserver& at);

/// Writes a file of the install record: staged in a private directory beside
/// `path`, then renamed over it. Owner-only on POSIX: a saved original may hold
/// what its own file (~/.claude.json is often 0600) keeps from others.
core::Result<std::monostate> write_file(const std::filesystem::path& path, std::string_view bytes);

/// The saved original of the record's entry `index`.
std::filesystem::path original_path(const std::filesystem::path& dir, std::size_t index);

const FileEdit* edit_for(const ClientPlan& plan, const std::filesystem::path& file);

/// Whether install published `entry`'s edit: recorded, or `live` still is the file,
/// or the staged file left its directory.
bool is_published(const RecordEntry& entry, const ConfigFile& live);

/// The edit `live` holds: `entry`'s, or the one it was updating when interrupted.
RecordEntry held_by(const RecordEntry& entry, const ConfigFile& live);

/// Whether `live` is, byte for byte, the config install wrote: the very file, when
/// install created it and the record can tell. A v0.2 record has no identity: its
/// exact bytes are the evidence there is.
bool is_as_installed(const RecordEntry& entry, const ConfigFile& live);

/// Digest of the entry install wrote. v0.2 recorded none for a plain entry: it
/// is this plan's when planning again over the original gives the recorded bytes.
std::string recorded_digest(const RecordEntry& entry, const FileEdit& edit,
                            const std::optional<ConfigFile>& original);

std::string unproven(const std::filesystem::path& file, const std::string& name);

/// Publishes one planned file, journaled in `record` before and confirmed after. A
/// refusal leaves the entry as planned, or, in an update, as it was before.
core::Result<std::monostate> publish_entry(std::vector<RecordEntry>& entries, std::size_t i,
                                           const std::string& bytes,
                                           const std::optional<ConfigFile>& original,
                                           const std::filesystem::path& record,
                                           const std::filesystem::path& recoveries,
                                           std::string& report, const InstallObserver& at);

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_INSTALL_STEPS_HPP
