// Where this binary lives, which release target it is, and who may replace it: a package
// manager, an image, this user. Shared by `ulsp update` (refuse to fight a manager) and
// `install --client` (write the path a client should launch).
#ifndef ULSP_ENGINE_UPDATE_INSTALL_LOCATION_HPP
#define ULSP_ENGINE_UPDATE_INSTALL_LOCATION_HPP

#include "engine/core/error.hpp"
#include "engine/update/release.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>

namespace ulsp::update {

/// Where a person finds a release and its files.
inline constexpr std::string_view kReleasesPage =
    "https://github.com/developerz-ai/universal-lsp/releases";

/// The package as `npx` is to be given it. By its bare name npx may run what it finds first:
/// the copy in its cache, however old (npm 8.19.4, 9.0.0 to 9.6.0), or the one the project it is
/// started in depends on (11.21 too). With the tag it asks the registry (ADR 0033).
inline constexpr std::string_view kNpmLatest = "@developerz.ai/ulsp@latest";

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

enum class ReplaceAccess : std::uint8_t { allowed, busy, denied, failed };
enum class ProbeWait : std::uint8_t { none, bounded };

struct ReplaceProbe {
    ReplaceAccess access = ReplaceAccess::allowed;
    std::error_code error;
};

/// Tests replacement access once by default, without writing. Bounded mode retries only
/// ERROR_SHARING_VIOLATION, never denial or other native failures. `first_block` is called once.
ReplaceProbe replaceable(const std::filesystem::path& executable, ProbeWait wait = ProbeWait::none,
                         const std::function<void()>& first_block = {});

/// Whether `executable` is part of a container: a mark of Docker or Podman in `root`, or a
/// file of the image's own (on an overlay, whose changes go with the container). A machine
/// somebody keeps in a container (LXC, WSL) has neither and counts as a machine. Linux only.
bool in_container(const std::filesystem::path& executable, const std::filesystem::path& root = "/");

/// The directory above `executable` that is called by a version (`…/ulsp/1.0.0/bin/ulsp`); ""
/// when none is. Whoever made it (mise, asdf, a person) replaces it as a whole, and has the
/// next version beside it: another binary in there would make its name a lie.
std::filesystem::path version_directory(const std::filesystem::path& executable);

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
