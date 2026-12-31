#include "engine/update/install_location.hpp"

#include "engine/update/replace.hpp"

#include <cctype>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/core/handles.hpp"

#include <windows.h>
#else
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <linux/magic.h>
#include <sys/vfs.h>
#endif

namespace ulsp::update {
namespace {

core::IoError no_self(const std::string& problem) {
    return core::IoError("update::current_executable", problem,
                         "run ulsp from a regular file on disk (not a deleted or memory file)");
}

/// The names release.yml's linux-packages job gives them (scripts/release-parity.test.ts).
std::string system_package_command(const std::string& version, bool arm64) {
    const std::string base = std::string(kReleasesPage) + "/download/v" + version + "/";
    const std::string deb = "ulsp_" + version + (arm64 ? "_arm64" : "_amd64") + ".deb";
    const std::string rpm = "ulsp-" + version + "-1." + (arm64 ? "aarch64" : "x86_64") + ".rpm";
    return "curl -fLO " + base + deb + " && sudo apt install ./" + deb +
           " (Debian, Ubuntu), or sudo dnf install " + base + rpm + " (Fedora, RHEL)";
}

} // namespace

core::Result<std::filesystem::path> current_executable() {
    std::filesystem::path path;
#if defined(_WIN32)
    std::vector<wchar_t> buffer(32768);
    const DWORD n = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n == 0 || n >= buffer.size()) {
        return core::fail(no_self("GetModuleFileNameW failed"));
    }
    path = std::filesystem::path(std::wstring(buffer.data(), n));
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size + 1);
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return core::fail(no_self("_NSGetExecutablePath failed"));
    }
    path = std::filesystem::path(buffer.data());
#else
    path = "/proc/self/exe";
#endif
    std::error_code error;
    std::filesystem::path resolved = std::filesystem::canonical(path, error);
    if (error) {
        return core::fail(no_self("cannot resolve " + path.string() + ": " + error.message()));
    }
    return resolved;
}

std::string_view release_target() noexcept {
#if defined(_WIN32)
    return "windows-x64";
#elif defined(__APPLE__) && defined(__aarch64__)
    return "darwin-arm64";
#elif defined(__APPLE__)
    return "darwin-x64";
#elif defined(__aarch64__)
    return "linux-arm64";
#else
    return "linux-x64";
#endif
}

std::string_view executable_name() noexcept {
#if defined(_WIN32)
    return "bin/ulsp.exe";
#else
    return "bin/ulsp";
#endif
}

Manager detect_manager(const std::filesystem::path& executable) {
    // Generic separators, lower-cased: one rule set for both path styles.
    std::string p = executable.generic_string();
    for (char& c : p) {
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (p.find("/node_modules/") != std::string::npos) {
        return Manager::npm;
    }
    if (p.find("/cellar/") != std::string::npos || p.starts_with("/opt/homebrew/") ||
        p.starts_with("/home/linuxbrew/")) {
        return Manager::homebrew;
    }
    if (p.find("/scoop/apps/") != std::string::npos) {
        return Manager::scoop;
    }
    if (p.find("/winget/packages/") != std::string::npos ||
        p.find("/winget/links/") != std::string::npos) {
        return Manager::winget;
    }
    if ((p.starts_with("/usr/") && !p.starts_with("/usr/local/")) || p.starts_with("/bin/") ||
        p.starts_with("/sbin/")) {
        return Manager::system_package;
    }
    return Manager::none;
}

bool replaceable(const std::filesystem::path& executable) {
    if (executable.filename() == previous_path(executable).filename()) {
        return false; // the copy to go back to, run in place of one that does not start
    }
    const std::filesystem::path dir = executable.parent_path();
#if defined(_WIN32)
    // Opened for what a replacement does to them, and closed again: a rename needs DELETE. A
    // program that has the file open and shares no deletion, as a virus scanner may for a moment,
    // is in the way and no refusal: Windows looks at the user's rights before it looks at that.
    const auto grants = [](const std::filesystem::path& path, DWORD access) {
        const auto opened = core::own_handle(::CreateFileW(
            path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        return opened != nullptr || ::GetLastError() == ERROR_SHARING_VIOLATION;
    };
    return grants(executable, DELETE) && grants(dir, FILE_ADD_FILE);
#else
    return ::access(executable.c_str(), W_OK) == 0 && ::access(dir.c_str(), W_OK | X_OK) == 0;
#endif
}

bool in_container([[maybe_unused]] const std::filesystem::path& executable,
                  [[maybe_unused]] const std::filesystem::path& root) {
#if defined(__linux__)
    std::error_code error;
    if (std::filesystem::exists(root / ".dockerenv", error) ||
        std::filesystem::exists(root / "run" / ".containerenv", error)) {
        return true;
    }

    struct statfs filesystem {};

    return ::statfs(executable.c_str(), &filesystem) == 0 &&
           static_cast<unsigned long>(filesystem.f_type) == OVERLAYFS_SUPER_MAGIC;
#else
    return false;
#endif
}

std::filesystem::path version_directory(const std::filesystem::path& executable) {
    for (std::filesystem::path dir = executable.parent_path(); dir.has_relative_path();
         dir = dir.parent_path()) {
        if (parse_version(dir.filename().string())) {
            return dir;
        }
    }
    return {};
}

bool updates_from_a_file(Manager manager) noexcept {
    return manager == Manager::winget || manager == Manager::system_package;
}

std::string manager_update_command(Manager manager) {
    switch (manager) {
    case Manager::none:
        return "ulsp update";
    case Manager::npm:
        return "npm install -g @developerz.ai/ulsp@latest";
    case Manager::homebrew:
        return "brew upgrade ulsp";
    case Manager::scoop:
        return "scoop update ulsp";
    case Manager::winget:
    case Manager::system_package:
        return ""; // updates_from_a_file
    }
    return "";
}

std::string manager_update_advice(Manager manager, const Version& release,
                                  std::string_view target) {
    switch (manager) {
    case Manager::npm:
        return manager_update_command(manager) + " (or use npx -y " + std::string(kNpmLatest) + ")";
    case Manager::winget:
        return "winget upgrade --manifest <a directory with the three DeveloperzAI.ulsp*.yaml of " +
               std::string(kReleasesPage) + "/tag/v" + release.to_string() + ">";
    case Manager::system_package:
        return system_package_command(release.to_string(), target.ends_with("-arm64"));
    case Manager::none:
    case Manager::homebrew:
    case Manager::scoop:
        break;
    }
    return manager_update_command(manager);
}

std::string_view to_string(Manager manager) noexcept {
    switch (manager) {
    case Manager::none:
        return "none";
    case Manager::npm:
        return "npm";
    case Manager::homebrew:
        return "Homebrew";
    case Manager::scoop:
        return "Scoop";
    case Manager::winget:
        return "winget";
    case Manager::system_package:
        return "a system package";
    }
    return "none";
}

} // namespace ulsp::update
