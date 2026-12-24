// `ulsp service install|uninstall|status [--dry-run] [--memory-high <size>]`
// (docs/engine/daemon.md, "Running as a service"): writes the user units from
// packaging/ (systemd on Linux, launchd on macOS), filled in for this binary.
//
// It writes files and prints the command that enables them — it never runs
// systemctl or launchctl: the product starts no other process (ADR 0003).
// Install then uninstall leaves the directory byte-identical to before.
#ifndef ULSP_ENGINE_DAEMON_SERVICE_HPP
#define ULSP_ENGINE_DAEMON_SERVICE_HPP

#include "engine/cli/answer.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::daemon {

enum class ServiceManager : std::uint8_t { systemd, launchd };

/// Where and for what the units are installed.
struct ServiceTarget {
    ServiceManager manager = ServiceManager::systemd;
    /// systemd: <config>/systemd/user; launchd: ~/Library/LaunchAgents.
    std::filesystem::path unit_dir;
    /// Uninstall removes `unit_dir` and its parents while empty, up to (not
    /// including) this one: what install created and nothing else holds.
    std::filesystem::path keep_dir;
    /// The `ulsp` binary the units start.
    std::filesystem::path executable;
    /// The daemon's socket (launchd needs it literally; systemd uses %t).
    std::filesystem::path socket;
    /// MemoryHigh; MemoryMax is 1.5x, the daemon's budget half.
    std::uint64_t memory_high = std::uint64_t{4} << 30;
    /// systemd: <runtime>/systemd/private exists when a user manager runs.
    bool manager_running = false;
};

struct ServiceFile {
    std::filesystem::path path;
    std::string contents;
};

/// Pure: `text` with every `@ULSP_<NAME>@` replaced from `values`. A
/// placeholder without a value is an InvariantError naming it.
std::string fill_placeholders(std::string_view text,
                              const std::map<std::string, std::string>& values);

/// Pure: the files `install` writes for `target`.
std::vector<ServiceFile> service_files(const ServiceTarget& target);

/// The target for this user and this binary on this platform. ConfigError
/// where there is no supported service manager (Windows).
ServiceTarget service_target_from_environment(std::uint64_t memory_high);

/// install | uninstall | status, against `target`.
cli::Answer install_service(const ServiceTarget& target, bool dry_run, cli::Output& out);
/// Exit 1 while the socket is enabled: nothing is removed then.
cli::Answer uninstall_service(const ServiceTarget& target, bool dry_run, cli::Output& out);
/// Exit 1 when a unit is not installed.
cli::Answer service_status(const ServiceTarget& target, cli::Output& out);

/// Runs `ulsp service …` for this user.
cli::Answer run_service(const cli::Parsed& parsed, cli::Output& out);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_DAEMON_SERVICE_HPP
