#ifndef ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP
#define ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP

#include "engine/core/error.hpp"
#include "engine/core/private_dir.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::install {

class ConfigLease;

class ClientInstallLock {
public:
    explicit ClientInstallLock(const std::filesystem::path& lock, bool dry_run);
    ~ClientInstallLock();

private:
    std::unique_ptr<ConfigLease> lease_;
};

std::string config_operation_id();

/// Whether the file with `identity`, staged in `staging`, reached its config's
/// name: publication is the only step that takes it out of that directory.
/// False also when the directory is gone and nothing can tell.
bool was_published(const std::filesystem::path& staging, std::string_view identity);

/// Removes the staging directories `operation` left in `dir`. A configuration
/// captured in one moves to `retention`, or stays when a conflict was already
/// reported at its path. Returns the paths kept, one line each.
std::string clear_staging(const std::filesystem::path& dir, std::string_view operation,
                          const std::filesystem::path& retention);

/// Recover a recorded capture when the live name is vacant. An active
/// capture and a competing save both take precedence over recovery.
core::Result<std::monostate> recover_config(const std::filesystem::path& file,
                                            std::string_view installed_sha256,
                                            const std::filesystem::path& original,
                                            std::string_view operation);

/// A staged config change. Capturing moves the actual destination into recovery
/// storage before checking its contents. Publication only creates a vacant
/// name, so a save by the editor during that interval always wins the name.
class ConfigPublication {
public:
    ConfigPublication(const std::filesystem::path& file, std::optional<std::string_view> bytes,
                      std::filesystem::path retention = {}, std::string_view operation = {});
    ~ConfigPublication();

    /// `identity`: also refuse another file that holds the expected bytes.
    core::Result<std::monostate> capture(std::string_view expected, std::string_view identity = {});
    /// Gives the config's name to the new contents. A failure changed nothing.
    core::Result<std::monostate> publish();
    /// After publish: retains the captured file and retires the journal.
    core::Result<std::monostate> settle();
    core::Result<std::monostate> finish();

    /// The staged file's identity, which publication keeps. Empty for a removal.
    const std::string& identity() const noexcept { return identity_; }

    const std::filesystem::path& staging() const noexcept { return staging_.path(); }

    /// Leave the staging directory for uninstall: the record could not be saved.
    void keep_staging() noexcept { staging_.keep_contents(true); }

    const std::filesystem::path& backup() const noexcept { return backup_; }

private:
    core::Result<std::monostate> rollback(core::IoError failure);

    std::filesystem::path file_;
    core::PrivateDir staging_;
    std::filesystem::path backup_;
    std::filesystem::path replacement_;
    std::filesystem::path retention_;
    std::string operation_;
    std::string identity_;
    bool captured_ = false;

    void retain_capture();
    std::unique_ptr<ConfigLease> lease_;
};

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP
