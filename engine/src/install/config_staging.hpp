// What a config edit leaves beside the config while it runs, and after it was
// killed: `.ulsp-edit-<operation>-<random>/`, private to this user, with
//
//   lease            locked while the edit runs; made first, and where it is gone the
//                    directory was being cleared away
//   destination      the config's name and the operation, until the edit is done
//   finished         `destination` from then on, until `previous` is where it is kept:
//                    nothing is put back any more, only cleared away
//   stage            where the new contents wait (a `.ulsp-tmp-*` directory of
//                    engine/src/edit) and the identity of the file they are in
//   expected.sha256  what a removal took away, or 1.2.0 replaced
//   previous         the config that was replaced or removed
//   conflict         `destination`, once the user was told to reconcile by hand
//   clearing         `stage`, once the directory is being cleared away
//
// Killed between making the `.ulsp-tmp-*` directory and naming it here, an edit leaves
// that one behind: private too, with a copy of the new contents and nothing of the user's.
//
// Up to 1.2.0 the new contents were in the same directory, as `replacement` with an
// empty `staged` beside it, and `previous` was moved there before they took the
// config's name: killed in between, the config was gone.
// Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_CONFIG_STAGING_HPP
#define ULSP_ENGINE_SRC_INSTALL_CONFIG_STAGING_HPP

#include "config_file.hpp"
#include "engine/core/error.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::install::staging {

inline constexpr std::string_view directory_prefix = ".ulsp-edit-";
/// Of the directories that engine/src/edit stages in.
inline constexpr std::string_view stage_prefix = ".ulsp-tmp-";
inline constexpr std::string_view destination = "destination";
inline constexpr std::string_view finished = "finished";
inline constexpr std::string_view stage_mark = "stage";
inline constexpr std::string_view expected = "expected.sha256";
inline constexpr std::string_view previous = "previous";
inline constexpr std::string_view conflict = "conflict";
inline constexpr std::string_view clearing = "clearing";

core::IoError failed(const std::filesystem::path& file, const std::string& problem);

/// The start of the directory's name. It names the operation from its creation, so
/// that an uninstall finds what an interrupted one left at any point.
std::string name(std::string_view operation);

/// What `destination` holds.
std::string destination_text(const std::filesystem::path& file, std::string_view operation);

/// A directory of this user's that no other account can enter; never a link.
bool is_private(const std::filesystem::path& path);

/// A regular file of this user's; never a link.
bool is_owned(const std::filesystem::path& path);

/// Opened without following a link; nullopt when absent or not a readable regular file.
std::optional<std::string> read_regular(const std::filesystem::path& path);

/// The private staging directories in `dir` whose name starts with `start`.
std::vector<std::filesystem::path> directories(const std::filesystem::path& dir,
                                               std::string_view start);

/// Where the new contents were staged, from the marker in `staging`.
struct Stage {
    std::filesystem::path dir;
    std::string identity;

    std::string text() const;
};

/// `marker`: `stage`, or `clearing`.
std::optional<Stage> read_stage(const std::filesystem::path& staging,
                                std::string_view marker = stage_mark);

/// The file in the stage's directory that is not the staged one: the config that a
/// swap took out. nullopt when there is none.
std::optional<std::filesystem::path> taken_out(const Stage& stage);

/// Whether the staged file still waits in its directory, under no other name.
bool still_staged(const Stage& stage);

/// Moves a captured file into its own directory under `retention`; the new
/// path, or nullopt when it must stay where it is (another filesystem).
std::optional<std::filesystem::path> relocate(const std::filesystem::path& captured,
                                              const std::filesystem::path& name,
                                              const std::filesystem::path& retention);

} // namespace ulsp::install::staging

#endif // ULSP_ENGINE_SRC_INSTALL_CONFIG_STAGING_HPP
