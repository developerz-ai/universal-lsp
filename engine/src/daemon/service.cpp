#include "engine/daemon/service.hpp"

#include "daemon/spawn.hpp"
#include "engine/core/error.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/session/memory_budget.hpp"
#include "service_templates.inc" // generated from packaging/ (engine/CMakeLists.txt)

#include <array>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <ostream>
#include <sstream>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view placeholder_open = "@ULSP_";
constexpr std::string_view enable_systemd =
    "systemctl --user daemon-reload && systemctl --user enable --now ulsp.socket";
constexpr std::string_view disable_systemd = "systemctl --user disable --now ulsp.socket";

/// "4G", "768M", "64K", else bytes: what systemd and humans both read.
std::string size_text(std::uint64_t bytes) {
    constexpr std::array<std::pair<std::uint64_t, char>, 3> units{
        {{std::uint64_t{1} << 30, 'G'}, {std::uint64_t{1} << 20, 'M'}, {1024, 'K'}}};
    for (const auto& [unit, suffix] : units) {
        if (bytes != 0 && bytes % unit == 0) {
            return std::to_string(bytes / unit) + suffix;
        }
    }
    return std::to_string(bytes);
}

/// A systemd ExecStart word: quoted, `%` escaped; what quoting cannot carry refused.
std::string systemd_word(const fs::path& path) {
    std::string out = "\"";
    for (const char c : path.string()) {
        if (c == '"' || c == '\\' || c == '\n' || c == '\r') {
            throw core::ConfigError("ulsp service",
                                    "'" + path.string() + "' cannot be written into a unit file",
                                    "install ulsp at a path without quotes or backslashes");
        }
        out += c;
        if (c == '%') {
            out += '%';
        }
    }
    return out + "\"";
}

std::string xml_text(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        default:
            out += c;
        }
    }
    return out;
}

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Replaces `file` whole: a crash leaves the old unit or the new one.
void write_file(const fs::path& file, const std::string& contents) {
    fs::create_directories(file.parent_path());
    const fs::path temp = file.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << contents;
        if (!out.flush()) {
            throw core::IoError("ulsp service", "cannot write '" + temp.string() + "'",
                                "check that the directory is writable");
        }
    }
    fs::rename(temp, file);
}

bool enabled(const ServiceTarget& target) {
    std::error_code ec;
    return target.manager == ServiceManager::systemd &&
           fs::exists(
               fs::symlink_status(target.unit_dir / "sockets.target.wants" / "ulsp.socket", ec));
}

/// launchd's per-user domain, `gui/<uid>`. Only a launchd target asks, and
/// service_target_from_environment never makes one on Windows.
std::string launchd_user_domain() {
#if defined(_WIN32)
    throw core::ConfigError("ulsp service", "launchd is macOS only",
                            "start the daemon through the shim (`ulsp serve`)");
#else
    return "gui/" + std::to_string(::getuid());
#endif
}

void print_next_step(const ServiceTarget& target, std::ostream& out) {
    out << "ulsp starts no other process: run this yourself to enable it:\n  ";
    if (target.manager == ServiceManager::launchd) {
        out << "launchctl bootstrap " << launchd_user_domain() << ' '
            << (target.unit_dir / "ai.developerz.ulsp.plist").string() << '\n';
        return;
    }
    out << enable_systemd << '\n';
    if (!target.manager_running) {
        out << "(no systemd user manager detected here: until one runs, the shim keeps "
               "spawning the daemon on demand)\n";
    }
}

} // namespace

std::string fill_placeholders(std::string_view text,
                              const std::map<std::string, std::string>& values) {
    std::string out;
    out.reserve(text.size());
    for (;;) {
        const auto at = text.find(placeholder_open);
        const auto close = at == std::string_view::npos
                               ? std::string_view::npos
                               : text.find('@', at + placeholder_open.size());
        if (close == std::string_view::npos) {
            out += text;
            return out;
        }
        const std::string name(
            text.substr(at + placeholder_open.size(), close - at - placeholder_open.size()));
        const auto value = values.find(name);
        if (value == values.end()) {
            throw core::InvariantError("ulsp service",
                                       "placeholder @ULSP_" + name + "@ has no value",
                                       "give it one in service.cpp or drop it from packaging/");
        }
        out += text.substr(0, at);
        out += value->second;
        text.remove_prefix(close + 1);
    }
}

std::vector<ServiceFile> service_files(const ServiceTarget& target) {
    const std::uint64_t high = target.memory_high;
    std::map<std::string, std::string> values{
        {"MEMORY_HIGH", size_text(high)},
        {"MEMORY_MAX", size_text(high + high / 2)},
        {"MEMORY_BUDGET", size_text(high / 2)},
    };
    if (target.manager == ServiceManager::launchd) {
        values["EXECUTABLE"] = xml_text(target.executable.string());
        values["SOCKET"] = xml_text(target.socket.string());
        return {{target.unit_dir / "ai.developerz.ulsp.plist",
                 fill_placeholders(templates::launchd_plist, values)}};
    }
    values["EXECUTABLE"] = systemd_word(target.executable);
    return {
        {target.unit_dir / "ulsp.socket", fill_placeholders(templates::systemd_socket, values)},
        {target.unit_dir / "ulsp.service", fill_placeholders(templates::systemd_service, values)}};
}

ServiceTarget service_target_from_environment(std::uint64_t memory_high) {
#if defined(_WIN32)
    (void)memory_high;
    throw core::ConfigError("ulsp service", "no supported service manager on Windows",
                            "start the daemon through the shim (`ulsp serve`)");
#else
    const char* home = std::getenv("HOME");
    if (home == nullptr || !fs::path(home).is_absolute()) {
        throw core::ConfigError("ulsp service", "HOME is unset or relative",
                                "set HOME to your home directory");
    }
    ServiceTarget target;
    target.memory_high = memory_high;
    target.executable = self_executable();
    target.socket = daemon_paths_from_environment().socket;
#if defined(__APPLE__)
    target.manager = ServiceManager::launchd;
    target.keep_dir = fs::path(home) / "Library";
    target.unit_dir = target.keep_dir / "LaunchAgents";
    target.manager_running = true;
#else
    const char* config = std::getenv("XDG_CONFIG_HOME");
    target.keep_dir = config != nullptr && fs::path(config).is_absolute()
                          ? fs::path(config)
                          : fs::path(home) / ".config";
    target.unit_dir = target.keep_dir / "systemd" / "user";
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    std::error_code ec;
    target.manager_running =
        runtime != nullptr && fs::exists(fs::path(runtime) / "systemd" / "private", ec);
#endif
    return target;
#endif
}

int install_service(const ServiceTarget& target, bool dry_run, std::ostream& out) {
    for (const auto& file : service_files(target)) {
        const auto existing = read_file(file.path);
        if (dry_run) {
            out << "would write " << file.path.string() << ":\n" << file.contents << '\n';
        } else if (existing == file.contents) {
            out << "unchanged " << file.path.string() << '\n';
        } else {
            write_file(file.path, file.contents);
            out << (existing ? "updated " : "wrote ") << file.path.string() << '\n';
        }
    }
    print_next_step(target, out);
    return 0;
}

int uninstall_service(const ServiceTarget& target, bool dry_run, std::ostream& out) {
    if (enabled(target)) {
        out << "ulsp.socket is enabled: run `" << disable_systemd
            << "` first, then uninstall again\n";
        return 1;
    }
    if (target.manager == ServiceManager::launchd) {
        out << "if loaded, first run: launchctl bootout " << launchd_user_domain()
            << "/ai.developerz.ulsp\n";
    }
    bool any = false;
    for (const auto& file : service_files(target)) {
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(file.path, ec))) {
            continue;
        }
        any = true;
        out << (dry_run ? "would remove " : "removed ") << file.path.string() << '\n';
        if (!dry_run) {
            fs::remove(file.path);
        }
    }
    if (!any) {
        out << "not installed in " << target.unit_dir.string() << '\n';
    }
    // The directories install created, while nothing else lives in them.
    for (fs::path dir = target.unit_dir;
         !dry_run && dir != target.keep_dir && dir.string().starts_with(target.keep_dir.string());
         dir = dir.parent_path()) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec) || !fs::is_empty(dir, ec) || ec) {
            break;
        }
        fs::remove(dir);
    }
    return 0;
}

int service_status(const ServiceTarget& target, std::ostream& out) {
    bool installed = true;
    for (const auto& file : service_files(target)) {
        const auto existing = read_file(file.path);
        installed = installed && existing.has_value();
        out << file.path.string() << ": "
            << (!existing                    ? "not installed"
                : *existing == file.contents ? "installed"
                                             : "installed, differs from this binary's (run "
                                               "`ulsp service install` to update)")
            << '\n';
    }
    if (target.manager == ServiceManager::systemd) {
        out << "enabled: " << (enabled(target) ? "yes" : "no") << '\n';
        out << "systemd user manager: " << (target.manager_running ? "running" : "not detected")
            << '\n';
    }
    std::error_code ec;
    const bool present = fs::is_socket(target.socket, ec);
    out << "socket: " << (present ? "present at " : "nothing at ") << target.socket.string()
        << (present ? "" : " (the shim spawns the daemon on demand)") << '\n';
    return installed ? 0 : 1;
}

int run_service_command(std::span<const std::string_view> args, std::ostream& out) {
    constexpr std::string_view usage =
        "usage: ulsp service install|uninstall|status [--dry-run] [--memory-high <size>]\n";
    if (args.empty()) {
        out << usage;
        return 2;
    }
    const std::string_view command = args[0];
    bool dry_run = false;
    std::uint64_t memory_high = ServiceTarget{}.memory_high;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--dry-run" && command != "status") {
            dry_run = true;
        } else if (args[i] == "--memory-high" && i + 1 < args.size() && command == "install") {
            memory_high = session::parse_memory_budget(args[++i]);
        } else {
            out << "ulsp service: unexpected '" << args[i] << "'\n" << usage;
            return 2;
        }
    }
    const ServiceTarget target = service_target_from_environment(memory_high);
    if (command == "install") {
        return install_service(target, dry_run, out);
    }
    if (command == "uninstall") {
        return uninstall_service(target, dry_run, out);
    }
    if (command == "status") {
        return service_status(target, out);
    }
    out << usage;
    return 2;
}

} // namespace ulsp::daemon
