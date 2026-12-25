#include "engine/daemon/service.hpp"

#include "daemon/spawn.hpp"
#include "engine/core/error.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/core/units.hpp"
#include "engine/daemon/protocol.hpp"
#include "service_templates.inc" // generated from packaging/ (engine/CMakeLists.txt)

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <optional>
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
std::string unit_size(std::uint64_t bytes) {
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
    if (const auto refused = core::move_file(temp, file)) {
        throw core::IoError("ulsp service",
                            "cannot replace '" + file.string() + "': " + refused.message(),
                            "check that the directory is writable");
    }
}

/// Whether a connection starts the daemon. nullopt under launchd: only launchd knows what
/// is loaded, and asking it is starting a process (ADR 0003).
std::optional<bool> enabled(const ServiceTarget& target) {
    if (target.manager != ServiceManager::systemd) {
        return std::nullopt;
    }
    std::error_code ec;
    return fs::exists(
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

/// The command that enables what install wrote: the user's to run, never ours.
std::string enable_command(const ServiceTarget& target) {
    return target.manager == ServiceManager::launchd
               ? "launchctl bootstrap " + launchd_user_domain() + " " +
                     core::shell_word((target.unit_dir / "ai.developerz.ulsp.plist").string())
               : std::string(enable_systemd);
}

/// One row of `data.files`: a unit and what became of it, as one word.
rpc::MutVal file_json(cli::Output& out, const fs::path& path, std::string_view state) {
    std::string word(state);
    std::ranges::replace(word, ' ', '_');
    const auto item = out.doc.object();
    out.doc.set(item, "path", out.doc.path(path));
    out.doc.set(item, "state", out.doc.string(word));
    return item;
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
        {"MEMORY_HIGH", unit_size(high)},
        {"MEMORY_MAX", unit_size(high + high / 2)},
        {"MEMORY_BUDGET", unit_size(high / 2)},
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

cli::Answer install_service(const ServiceTarget& target, bool dry_run, cli::Output& out) {
    cli::Answer answer;
    const auto files = out.doc.array();
    for (const auto& file : service_files(target)) {
        const auto existing = read_file(file.path);
        const std::string_view state = existing == file.contents ? "unchanged"
                                       : dry_run                 ? "would write"
                                       : existing                ? "updated"
                                                                 : "wrote";
        if (!dry_run && existing != file.contents) {
            write_file(file.path, file.contents);
        }
        answer.text += std::string(state) + " " + file.path.string() +
                       (dry_run ? ":\n" + file.contents + "\n" : "\n");
        const auto item = file_json(out, file.path, state);
        out.doc.set(item, "contents", out.doc.string(file.contents));
        out.doc.push(files, item);
    }
    out.doc.set(out.data, "dry_run", out.doc.boolean(dry_run));
    out.doc.set(out.data, "files", files);
    answer.next.push_back(enable_command(target));
    answer.summary = "enable the units with: " + answer.next.back();
    answer.text += "ulsp starts no other process: run this yourself to enable it:\n  " +
                   answer.next.back() + "\n";
    if (!target.manager_running) {
        answer.text += "(no systemd user manager detected here: until one runs, the shim keeps "
                       "spawning the daemon on demand)\n";
    }
    return answer;
}

cli::Answer uninstall_service(const ServiceTarget& target, bool dry_run, cli::Output& out) {
    cli::Answer answer;
    const auto files = out.doc.array();
    out.doc.set(out.data, "dry_run", out.doc.boolean(dry_run));
    out.doc.set(out.data, "files", files);
    if (enabled(target).value_or(false)) {
        answer.exit = cli::Exit::verdict_false;
        answer.next.emplace_back(disable_systemd);
        answer.summary = "ulsp.socket is enabled: run `" + std::string(disable_systemd) +
                         "` first, then uninstall again";
        return answer;
    }
    if (target.manager == ServiceManager::launchd) {
        answer.text = "if loaded, first run: launchctl bootout " + launchd_user_domain() +
                      "/ai.developerz.ulsp\n";
    }
    const std::string_view state = dry_run ? "would remove" : "removed";
    std::size_t gone = 0;
    for (const auto& file : service_files(target)) {
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(file.path, ec))) {
            continue;
        }
        ++gone;
        answer.text += std::string(state) + " " + file.path.string() + "\n";
        out.doc.push(files, file_json(out, file.path, state));
        if (!dry_run) {
            fs::remove(file.path);
        }
    }
    answer.summary = gone == 0 ? "not installed in " + target.unit_dir.string()
                               : std::string(state) + " " + std::to_string(gone) + " units";
    if (gone == 0) {
        answer.text += answer.summary + "\n";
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
    return answer;
}

cli::Answer service_status(const ServiceTarget& target, cli::Output& out) {
    cli::Answer answer;
    auto& doc = out.doc;
    bool installed = true;
    const auto files = doc.array();
    for (const auto& file : service_files(target)) {
        const auto existing = read_file(file.path);
        installed = installed && existing.has_value();
        const std::string_view state = !existing                    ? "not installed"
                                       : *existing == file.contents ? "installed"
                                                                    : "differs";
        answer.text += file.path.string() + ": " +
                       (state == "differs" ? "installed, differs from this binary's (run "
                                             "`ulsp service install` to update)"
                                           : std::string(state)) +
                       "\n";
        doc.push(files, file_json(out, file.path, state));
    }
    if (const auto on = enabled(target)) {
        answer.text +=
            std::string("enabled: ") + (*on ? "yes" : "no") +
            "\nsystemd user manager: " + (target.manager_running ? "running" : "not detected") +
            "\n";
        doc.set(out.data, "enabled", doc.boolean(*on));
    } else {
        answer.text +=
            "loaded: ask `launchctl print " + launchd_user_domain() + "/ai.developerz.ulsp`\n";
    }
    std::error_code ec;
    const bool present = fs::is_socket(target.socket, ec);
    answer.text += std::string("socket: ") + (present ? "present at " : "nothing at ") +
                   target.socket.string() +
                   (present ? "" : " (the shim spawns the daemon on demand)") + "\n";
    doc.set(out.data, "manager",
            doc.string(target.manager == ServiceManager::systemd ? "systemd" : "launchd"));
    doc.set(out.data, "manager_running", doc.boolean(target.manager_running));
    doc.set(out.data, "installed", doc.boolean(installed));
    doc.set(out.data, "files", files);
    doc.set(out.data, "socket", doc.path(target.socket));
    doc.set(out.data, "socket_present", doc.boolean(present));
    answer.summary = installed ? "the units are installed" : "the units are not installed";
    if (!installed) {
        answer.exit = cli::Exit::verdict_false;
        answer.next.emplace_back("ulsp service install");
    }
    return answer;
}

cli::Answer run_service(const cli::Parsed& parsed, cli::Output& out) {
    const std::string_view verb = parsed.command->sub;
    const std::uint64_t memory_high =
        verb == "install" ? core::parse_size(parsed.text("--memory-high"), "--memory-high")
                          : ServiceTarget{}.memory_high;
    const ServiceTarget target = service_target_from_environment(memory_high);
    const bool dry_run = parsed.has("--dry-run");
    return verb == "install"     ? install_service(target, dry_run, out)
           : verb == "uninstall" ? uninstall_service(target, dry_run, out)
                                 : service_status(target, out);
}

} // namespace ulsp::daemon
