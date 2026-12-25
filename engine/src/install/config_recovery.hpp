// What a config edit that was killed left (config_staging.hpp): whether it was
// published, the config it took put back, the rest cleared away. Private to
// engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_CONFIG_RECOVERY_HPP
#define ULSP_ENGINE_SRC_INSTALL_CONFIG_RECOVERY_HPP

#include "engine/core/error.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::install {

/// Whether the file with `identity`, staged by the edit of `staging`, reached its
/// config's name: publication is the only step that takes it out of its directory.
/// False also when the directory is gone and nothing can tell.
bool was_published(const std::filesystem::path& staging, std::string_view identity);

/// Removes the staging directories `operation` left in `dir`. A configuration
/// captured in one moves to `retention`, or stays when that cannot take it or a conflict
/// was already reported at its path. Returns the paths kept, one line each; what stays is
/// the user's from then on, and no command names it again.
std::string clear_staging(const std::filesystem::path& dir, std::string_view operation,
                          const std::filesystem::path& retention);

/// Recover a recorded capture when the live name is vacant. An active
/// capture and a competing save both take precedence over recovery.
core::Result<std::monostate> recover_config(const std::filesystem::path& file,
                                            std::string_view installed_sha256,
                                            const std::filesystem::path& original,
                                            std::string_view operation);

/// What an edit that was killed left of a config.
struct Leftover {
    std::filesystem::path previous; ///< what the config held before
    bool finished = false;          ///< the config is as the edit wanted it, also when gone
};

/// The one of `file`; an edit that was not finished comes first.
std::optional<Leftover> leftover_of(const std::filesystem::path& file);

/// Settles every edit of `file` that was killed, whichever operation it was of, where
/// no record names one: puts a config that is gone back, else retains what they took,
/// and clears their directories. Fails while such an edit still runs. Returns the
/// report, "" when there was nothing.
core::Result<std::string> recover_leftovers(const std::filesystem::path& file,
                                            const std::filesystem::path& retention);

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_CONFIG_RECOVERY_HPP
