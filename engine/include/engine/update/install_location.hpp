// Where this binary lives, which release target it is, and whether a package
// manager owns it. Shared by `ulsp update` (refuse to fight a manager) and
// `install --client` (write the path a client should launch).
#ifndef ULSP_ENGINE_UPDATE_INSTALL_LOCATION_HPP
#define ULSP_ENGINE_UPDATE_INSTALL_LOCATION_HPP

#include "engine/core/error.hpp"
#include "engine/update/release.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::update {

/// Where a person finds a release and its files.
inline constexpr std::string_view kReleasesPage =
    "https://github.com/developerz-ai/universal-lsp/releases";

/// The running executable, symlinks resolved.
core::Result<std::filesystem::path> current_executable();

/// This build's release target: `linux-x64`, `darwin-arm64`, `windows-x64`, ...
/// (the names scripts/release/package.ts uses).
std::string_view release_target() noexcept;

/// `bin/ulsp` or `bin/ulsp.exe`, the member name inside a release tarball.
std::string_view executable_name() noexcept;

enum class Manager : std::uint8_t { none, npm, homebrew, scoop, winget, system_package };

/// Classifies by path alone, so it is pure and testable on every OS.
Manager detect_manager(const std::filesystem::path& executable);

/// The command that updates an install owned by `manager`, as a shell takes it; empty where
/// it takes a file of the release first (`updates_from_a_file`).
std::string manager_update_command(Manager manager);

/// Owned by a package no repository carries: its next version is a file of the release, so
/// `manager_update_advice` names one that has to exist.
bool updates_from_a_file(Manager manager) noexcept;

/// How to bring an install owned by `manager` to `release`, on `target` (a
/// `release_target()`), for a sentence.
std::string manager_update_advice(Manager manager, const Version& release,
                                  std::string_view target = release_target());

std::string_view to_string(Manager manager) noexcept;

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_INSTALL_LOCATION_HPP
