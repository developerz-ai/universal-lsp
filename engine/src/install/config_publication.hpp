#ifndef ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP
#define ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP

#include "engine/core/error.hpp"
#include "engine/core/private_dir.hpp"

#include <memory>
#include <optional>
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
std::string hook_digest(std::string_view value);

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

    core::Result<std::monostate> capture(std::string_view expected);
    core::Result<std::monostate> finish();

    const std::filesystem::path& backup() const noexcept { return backup_; }

private:
    core::Result<std::monostate> rollback(core::IoError failure);

    std::filesystem::path file_;
    core::PrivateDir staging_;
    std::filesystem::path backup_;
    std::filesystem::path replacement_;
    std::filesystem::path retention_;
    std::string operation_;
    bool captured_ = false;

    void retain_capture();
    std::unique_ptr<ConfigLease> lease_;
};

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_CONFIG_PUBLICATION_HPP
