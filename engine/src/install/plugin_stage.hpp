// One plugin tree on its way into the store: fetched from the forge, staged in
// a directory of the store, loaded the way the daemon will load it. Private to
// engine/src/install (plugin_install.cpp drives it).
#ifndef ULSP_ENGINE_SRC_INSTALL_PLUGIN_STAGE_HPP
#define ULSP_ENGINE_SRC_INSTALL_PLUGIN_STAGE_HPP

#include "engine/core/private_dir.hpp"
#include "engine/install/plugin_install.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/plugin/registry.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::install {

/// The first 12 digits of a commit id, for messages.
std::string short_id(std::string_view commit);

/// `dir`, created owner-only with its parents. Throws `IoError`.
const std::filesystem::path& created_dir(const std::filesystem::path& dir);

struct Fetched {
    std::string commit;
    std::string content;
    std::vector<TreeFile> files;
};

/// The forge's archive of `ref`, with the commit it was cut from. Throws
/// `IoError` (fetch) or `IntegrityError` (not an archive of that commit).
Fetched fetch_tree(const PluginEnv& env, const std::string& git, const std::string& ref);

/// What becomes of a tree whose plugin is for another version of ulsp. One that is already
/// pinned is kept: its bytes are the pinned ones, and the store lacking it would stop every
/// change to the pins beside it.
enum class OtherEngine : std::uint8_t { refuse, keep };

/// A fetched tree in a staging directory of the store. Constructing it writes
/// the files, proves the disk holds exactly them, and loads the plugin; the
/// archive's bytes are then let go — only the commit, the hash and the loaded
/// plugin stay in memory, however many trees one command stages. The store is
/// untouched until `publish`.
class Staged {
public:
    /// `origin` names the source (`<git>@<commit>`) in errors.
    Staged(const PluginEnv& env, std::string origin, Fetched fetched,
           OtherEngine other = OtherEngine::refuse);

    /// Why this ulsp does not load a tree that was kept: it has no name(), version() or plugin().
    const std::optional<plugin::EngineRefused>& refused() const noexcept { return refused_; }

    const std::string& name() const noexcept { return report_.name; }

    const std::string& version() const noexcept { return report_.version; }

    const std::string& commit() const noexcept { return commit_; }

    const std::string& content() const noexcept { return content_; }

    const plugin::Plugin& plugin() const;

    /// Throws `IntegrityError` when the store already holds a directory under
    /// this tree's hash with other bytes. Run for every tree of a command
    /// before any `publish`.
    void check_destination(const std::filesystem::path& store) const;

    /// Moves the tree into `store` in one rename; one already there (checked
    /// above, or published meanwhile by another project) must be the same bytes.
    void publish(const std::filesystem::path& store) const;

private:
    std::filesystem::path destination(const std::filesystem::path& store) const;

    std::string origin_;
    std::string commit_;
    std::string content_;
    core::PrivateDir staging_;
    std::filesystem::path tree_;
    plugin::CheckReport report_;
    std::optional<plugin::Plugin> plugin_;
    std::optional<plugin::EngineRefused> refused_;
};

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_PLUGIN_STAGE_HPP
