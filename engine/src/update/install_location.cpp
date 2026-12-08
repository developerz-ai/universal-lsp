#include "engine/update/install_location.hpp"

#include <cctype>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace ulsp::update {
namespace {

core::IoError no_self(const std::string& problem) {
    return core::IoError("update::current_executable", problem,
                         "run ulsp from a regular file on disk (not a deleted or memory file)");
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

std::string_view manager_update_command(Manager manager) noexcept {
    switch (manager) {
    case Manager::none:
        return "ulsp self-update";
    case Manager::npm:
        return "npm install -g @developerz.ai/ulsp@latest (or use npx -y @developerz.ai/ulsp)";
    case Manager::homebrew:
        return "brew upgrade ulsp";
    case Manager::scoop:
        return "scoop update ulsp";
    case Manager::winget:
        return "winget upgrade DeveloperzAI.ulsp";
    case Manager::system_package:
        return "your distribution's package manager (apt upgrade ulsp / dnf upgrade ulsp)";
    }
    return "ulsp self-update";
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
