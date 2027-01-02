#ifndef ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP
#define ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP

#include "engine/core/error.hpp"
#include "engine/core/private_dir.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::edit::detail {
class StagedFile;
} // namespace ulsp::edit::detail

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

/// A staged config change. A replacement swaps names with the config, as the write
/// tools do (engine/src/edit/staged_file_*.hpp): whenever this process ends, the name
/// holds all of the old contents or all of the new. What the swap takes out is held
/// against what the edit was planned on, so a save by the editor meanwhile goes back.
/// Where the disk has no swap it is done in steps, and for a moment nothing has the name; where it
/// has no second names either it is renamed over, and a save right before that is lost.
/// A new config and a removal only ever create, or take, the name.
class ConfigPublication {
public:
    /// `bytes`: nullopt removes the config.
    ConfigPublication(const std::filesystem::path& file, std::optional<std::string_view> bytes,
                      std::filesystem::path retention = {}, std::string_view operation = {});
    ~ConfigPublication();

    /// Only for a config that is there: that it is the one expected. A removal moves it
    /// away here. `identity`: also refuse another file that holds the expected bytes.
    core::Result<std::monostate> capture(std::string_view expected, std::string_view identity = {});
    /// Gives the config's name to the new contents. A failure changed nothing.
    /// `before_swap` runs between the last check and the swap (tests).
    core::Result<std::monostate> publish(const std::function<void()>& before_swap = {});
    /// After publish: retains the captured file and retires the journal.
    core::Result<std::monostate> settle();
    core::Result<std::monostate> finish();

    /// The staged file's identity, which publication keeps. Empty for a removal.
    const std::string& identity() const noexcept { return identity_; }

    const std::filesystem::path& staging() const noexcept { return staging_.path(); }

    /// Leave the staging directory for uninstall: the record could not be saved.
    void keep_staging();

    /// Where the config from before is, once it was replaced or removed.
    const std::filesystem::path& backup() const noexcept { return backup_; }

private:
    void mark(std::string_view name, std::string_view text) const;
    /// Whether `path` holds the config the edit was planned on.
    bool holds_expected(const std::filesystem::path& path) const;
    /// Whether what is held is the staged file, and not one that was taken out.
    bool holds_staged() const;
    core::Result<std::monostate> remove_captured();
    core::Result<std::monostate> replace_captured(const std::function<void()>& before_swap);
    core::Result<std::monostate> replace_without_swap();
    core::Result<std::monostate> rename_over();
    void keep_taken_out();
    core::Result<std::monostate> put_back();
    core::Result<std::monostate> rollback(core::IoError failure);
    core::Result<std::monostate> conflict(core::IoError failure);
    void retain_capture();

    std::filesystem::path file_;
    core::PrivateDir staging_;
    std::filesystem::path backup_;
    std::filesystem::path retention_;
    std::string operation_;
    std::string identity_;
    std::string expected_;
    std::string expected_identity_;
    bool capturing_ = false;                           // capture() took a config that is there
    bool captured_ = false;                            // `backup_` holds it
    std::unique_ptr<edit::detail::StagedFile> staged_; // null for a removal
    std::unique_ptr<ConfigLease> lease_;
};

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP
