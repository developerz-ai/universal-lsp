// The languages one workspace parses: the official ones plus the plugins its
// `ulsp.lock` pins, loaded from the plugin store and verified against their
// content hashes (plugin::load_locked_plugins). Never fetched: a pin the store
// lacks is the load's error, naming `ulsp plugin install` (ADR 0018).
//
// The registry is replaceable: `ulsp.lock` changes under a running daemon (an
// agent runs `ulsp plugin install`). `refresh` notices, by the file's identity
// and then its bytes, and makes a new registry current. Whoever took the old
// one — an open document, a snapshot, an index — keeps it alive through its
// shared_ptr until it lets go: nothing is ever read through a dangling
// `const Language*`.
#ifndef ULSP_ENGINE_SESSION_WORKSPACE_LANGUAGES_HPP
#define ULSP_ENGINE_SESSION_WORKSPACE_LANGUAGES_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/session/cache_writer.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace ulsp::session {

/// `base` and the plugins `<root>/ulsp.lock` pins, loaded from `store`; `base`
/// itself, shared, when there is no lockfile. Throws PluginError,
/// IntegrityError or ConfigError as plugin::load_locked_plugins does, and
/// ConfigError when a pinned language clashes with one of `base`'s.
std::shared_ptr<const analysis::parse::LanguageRegistry>
load_workspace_languages(const std::filesystem::path& root, const std::filesystem::path& store,
                         const analysis::parse::LanguageRegistry& base);

class WorkspaceLanguages {
public:
    /// The official languages, asked for only when the workspace's are first
    /// loaded; what it returns outlives this.
    using Base = std::function<const analysis::parse::LanguageRegistry&()>;

    /// Loads nothing yet, and builds no registry.
    WorkspaceLanguages(std::filesystem::path root, std::filesystem::path store, Base base);

    /// The languages now, loaded on first use. Thread-safe. Throws what
    /// load_workspace_languages throws; the next call tries again.
    std::shared_ptr<const analysis::parse::LanguageRegistry> current();

    /// Loads the languages again when `ulsp.lock` holds other bytes than the
    /// current ones were loaded from. True: current() is a new registry.
    /// Thread-safe. When the new ones fail to load it throws, and nothing is
    /// current: the next current() loads, and throws, again — never an answer
    /// from languages the lockfile no longer names.
    bool refresh();

    /// Releases the compiled queries of the languages `base` does not have:
    /// the base's are shared, and dropped by their own owner.
    void drop_queries() noexcept;

private:
    /// Loads under `mutex_`.
    void load();

    const std::filesystem::path root_;
    const std::filesystem::path lockfile_;
    const std::filesystem::path store_;
    const Base base_;
    std::mutex mutex_;
    std::shared_ptr<const analysis::parse::LanguageRegistry> current_;
    /// What base_ gave, once current_ was first loaded.
    const analysis::parse::LanguageRegistry* official_ = nullptr;
    /// The lockfile as current_ was loaded from: identity, then bytes (nullopt:
    /// there was none).
    std::optional<FileIdentity> seen_;
    std::optional<std::string> bytes_;
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_WORKSPACE_LANGUAGES_HPP
