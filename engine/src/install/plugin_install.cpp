#include "engine/install/plugin_install.hpp"

#include "analysis/parse/plugin_languages.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "install/config_lease.hpp"
#include "install/plugin_stage.hpp"

#include <algorithm>
#include <fstream>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

using plugin::LockedPlugin;
using plugin::Lockfile;

constexpr const char* seam = "ulsp plugin";

/// One mutating command per project at a time: two that read the same
/// ulsp.lock would each write it back without the other's pin. The lease is a
/// file beside the lockfile, so every writer of that lockfile contends on it
/// whatever cache directory it runs with.
class Lease {
public:
    explicit Lease(const PluginEnv& env) : lease_(prepared(env), ConfigLease::Mode::client) {
        if (!lease_.valid()) {
            throw ProjectNotReady(seam,
                                  "another `ulsp plugin` command is changing " +
                                      (env.root / "ulsp.lock").generic_string() + " (its lease " +
                                      plugin_lease_path(env).generic_string() +
                                      " is held, or cannot be opened)",
                                  "wait for it to finish, then run this again");
        }
    }

private:
    /// `<root>/.ulsp/`, which must be a directory of the checkout itself: a
    /// link there would have the lease, and the `.gitignore` below, written
    /// into whatever it points at. The `.gitignore` (ADR 0014: `.ulsp/` is
    /// never committed) is published through a handle on that directory,
    /// without replacing or following anything already named so.
    static fs::path prepared(const PluginEnv& env) {
        const fs::path lease = plugin_lease_path(env);
        const fs::path dir = lease.parent_path();
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(dir, ec))) {
            fs::create_directory(dir, ec);
            if (ec) {
                throw core::IoError(
                    seam, "cannot create " + dir.generic_string() + " (" + ec.message() + ")",
                    "the project root must be writable: ulsp.lock is written there");
            }
        }
        if (!fs::is_directory(fs::symlink_status(dir, ec))) {
            throw ProjectNotReady(seam,
                                  dir.generic_string() +
                                      " is a link or a file, not a directory of this project",
                                  "ulsp keeps its lease there and follows no link to do it; "
                                  "replace it with a real directory (or delete it)");
        }
        if (!fs::exists(fs::symlink_status(dir / ".gitignore", ec))) {
            try {
                const core::PrivateDir staging(dir, ".ignore-");
                std::ofstream(staging.path() / ".gitignore", std::ios::binary) << "*\n";
                staging.publish_new(".gitignore", ".gitignore");
            } catch (const core::IoError&) {
                // Another command published it meanwhile: then it is there.
                if (!fs::exists(fs::symlink_status(dir / ".gitignore", ec))) {
                    throw;
                }
            }
        }
        return lease;
    }

    ConfigLease lease_;
};

LockedPlugin* find(Lockfile& lock, std::string_view name) {
    const auto it = std::find_if(lock.plugins.begin(), lock.plugins.end(),
                                 [&](const LockedPlugin& p) { return p.name == name; });
    return it == lock.plugins.end() ? nullptr : &*it;
}

std::optional<Lockfile> read_lock(const PluginEnv& env) {
    try {
        return plugin::load_lockfile(env.root);
    } catch (const core::ConfigError& e) {
        throw ProjectNotReady(e.seam(), e.problem(), e.fix());
    }
}

Lockfile required_lock(const PluginEnv& env) {
    std::optional<Lockfile> lock = read_lock(env);
    if (!lock.has_value()) {
        throw ProjectNotReady(seam, "there is no ulsp.lock in " + env.root.generic_string(),
                              "run it in the project's root (or pass --root), or pin a first "
                              "plugin with `ulsp plugin install <git-url>`");
    }
    return std::move(*lock);
}

/// A version 1 pin has no content hash: nothing can be checked against it, so
/// nothing but the migration (`restore_plugins`) may rewrite the file.
void refuse_unmigrated(const Lockfile& lock) {
    for (const LockedPlugin& pin : lock.plugins) {
        if (pin.content.empty()) {
            throw ProjectNotReady(
                seam, "ulsp.lock is version 1: plugin '" + pin.name + "' has no content hash",
                "run `ulsp plugin install` with no URL once: it fetches each pin at its commit "
                "and rewrites the file as version 2. A pin that can no longer be fetched: delete "
                "its table from ulsp.lock");
        }
    }
}

LockedPlugin& required_pin(Lockfile& lock, std::string_view name) {
    if (LockedPlugin* pin = find(lock, name)) {
        return *pin;
    }
    throw core::ConfigError(seam, "ulsp.lock pins no plugin named '" + std::string(name) + "'",
                            "`ulsp plugin list` shows the names");
}

/// The next ulsp.lock, staged in a directory of our own beside the file:
/// constructing it proves the project root can be written before any tree is
/// published; `commit` renames it over the old one.
class LockWrite {
public:
    LockWrite(const fs::path& root, const Lockfile& lock) : staging_(root, ".ulsp-lock-") {
        const std::string text = plugin::render_lockfile(lock);
        const fs::path staged = staging_.path() / "ulsp.lock";
        std::ofstream out(staged, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            throw core::IoError(seam, "cannot write " + staged.generic_string(),
                                "check the disk space and permissions of the project root");
        }
    }

    void commit() const { staging_.replace("ulsp.lock", "ulsp.lock"); }

private:
    core::PrivateDir staging_;
};

using StagedList = std::vector<std::unique_ptr<Staged>>;

/// The line for a pin that stays although this ulsp does not load it.
std::string not_loaded(const LockedPlugin& pin, const std::string& problem,
                       const std::string& fix) {
    return "warning: " + problem + " (" + fix + "). Until `ulsp plugin install " + pin.git +
           "@<ref>` moves it, or `ulsp plugin remove " + pin.name +
           "` drops it, ulsp serves no index of this project\n";
}

/// Loads the whole set `lock` would pin — each staged tree as staged, every
/// other pin from the store, verified against its hash — beside the official
/// plugins, once each, then builds the languages `ulsp serve` would
/// (parse::with_plugins), which also refuses a shebang or an alias two
/// languages claim. Throws what a clash, a missing pin or an edited store throws.
///
/// A pin for another version of ulsp stops nothing: with two of them, each would
/// keep the other from moving to one made for this version. Returns a warning for each.
std::string check_together(const PluginEnv& env, const Lockfile& lock, const StagedList& staged) {
    const std::string lockfile = (env.root / plugin::lockfile_name).generic_string();
    std::vector<plugin::Plugin> pinned;
    std::string warnings;
    for (const LockedPlugin& pin : lock.plugins) {
        const auto it = std::find_if(staged.begin(), staged.end(),
                                     [&](const auto& s) { return s->content() == pin.content; });
        try {
            if (it == staged.end()) {
                pinned.push_back(plugin::load_stored_plugin(env.store, pin, env.options, lockfile));
            } else if (const auto& why = (*it)->refused()) {
                warnings += not_loaded(pin, plugin::of_pin(pin, why->problem()), why->fix());
            } else {
                pinned.push_back((*it)->plugin());
            }
        } catch (const plugin::EngineRefused& why) {
            warnings += not_loaded(pin, why.problem(), why.fix());
        }
    }
    std::vector<plugin::Plugin> all = plugin::load_official_plugins(env.options);
    all.insert(all.end(), pinned.begin(), pinned.end());
    const plugin::Registry clash_check(std::move(all), env.options.budget);
    static_cast<void>(analysis::parse::with_plugins(analysis::parse::LanguageRegistry::builtin(),
                                                    std::move(pinned), env.options.budget));
    return warnings;
}

/// Why this ulsp refuses `pin`, if the store holds it and its `engine` is all there is to
/// know. What else can be wrong with a stored plugin its state says, or serving it.
std::optional<plugin::EngineRefused> engine_refused(const PluginEnv& env, const LockedPlugin& pin) {
    try {
        static_cast<void>(plugin::load_stored_plugin(env.store, pin, env.options, seam));
    } catch (const plugin::EngineRefused& why) {
        return why;
    } catch (const core::PluginError&) {
        return std::nullopt;
    } catch (const core::IntegrityError&) {
        return std::nullopt;
    }
    return std::nullopt;
}

/// Steps 4-6 of plugin_install.hpp: stage the lockfile, publish, rename.
void commit(const PluginEnv& env, const Lockfile& lock, const StagedList& staged,
            bool write_lockfile) {
    // Every destination that already exists is hashed before the first tree
    // moves: an edited store entry refuses the whole command, not its tail.
    for (const auto& tree : staged) {
        tree->check_destination(env.store);
    }
    const auto publish_all = [&] {
        for (const auto& tree : staged) {
            tree->publish(env.store);
        }
    };
    if (!write_lockfile) {
        publish_all();
        return;
    }
    // The lockfile is staged first, so a root that cannot take it fails
    // before any tree moves.
    LockWrite next(env.root, lock);
    publish_all();
    next.commit();
}

core::IntegrityError other_bytes(const LockedPlugin& pin, const std::string& served) {
    return {seam,
            pin.name + ": " + pin.git + " at " + pin.commit + " has content " + served +
                ", ulsp.lock pins " + pin.content,
            "the forge serves other files for this commit than were pinned, or ulsp.lock was "
            "edited; nothing was installed. If the source is trusted, `ulsp plugin remove " +
                pin.name + "` and install it again"};
}

} // namespace

fs::path plugin_lease_path(const PluginEnv& env) {
    return env.root / ".ulsp" / "plugin.lease";
}

std::string install_plugin(const PluginEnv& env, const PluginSource& source) {
    const Lease lease(env);
    Lockfile lock = read_lock(env).value_or(Lockfile{});
    refuse_unmigrated(lock);
    StagedList staged;
    Fetched fetched = fetch_tree(env, source.git, source.ref);
    // By repository first, whatever the manifest inside now calls itself: a
    // commit already pinned must still be the pinned bytes.
    const std::string repository = repository_key(source.git);
    const auto same_git =
        std::find_if(lock.plugins.begin(), lock.plugins.end(),
                     [&](const LockedPlugin& p) { return repository_key(p.git) == repository; });
    if (same_git != lock.plugins.end() && same_git->commit == fetched.commit &&
        same_git->content != fetched.content) {
        throw other_bytes(*same_git, fetched.content);
    }
    const std::string origin = source.git + "@" + short_id(fetched.commit);
    staged.push_back(std::make_unique<Staged>(env, origin, std::move(fetched)));
    const Staged& tree = *staged.front();
    if (same_git != lock.plugins.end() && same_git->name != tree.name()) {
        throw core::PluginError(origin,
                                "the plugin is now named '" + tree.name() +
                                    "', ulsp.lock pins this repository as '" + same_git->name + "'",
                                "one repository is one pin: run `ulsp plugin remove " +
                                    same_git->name + "` first, then install it under its new name");
    }
    LockedPlugin pin{tree.name(), source.git, source.ref, tree.commit(), tree.content()};
    std::string was = "new";
    if (LockedPlugin* old = find(lock, pin.name)) {
        if (repository_key(old->git) != repository) {
            throw core::ConfigError(
                seam, "ulsp.lock already pins a plugin named '" + pin.name + "' from " + old->git,
                "run `ulsp plugin remove " + pin.name + "` first if this repository replaces it");
        }
        was = old->commit == pin.commit ? "unchanged" : "was " + short_id(old->commit);
        *old = pin;
    } else {
        lock.plugins.push_back(pin);
    }
    const std::string warnings = check_together(env, lock, staged);
    commit(env, lock, staged, true);
    return "installed " + pin.name + " " + tree.version() + " from " + pin.git + " at " + pin.ref +
           " (" + short_id(pin.commit) + ", " + was + ")\n" + warnings;
}

std::string restore_plugins(const PluginEnv& env) {
    const Lease lease(env);
    Lockfile lock = required_lock(env);
    StagedList staged;
    std::string out;
    bool migrated = false;
    for (LockedPlugin& pin : lock.plugins) {
        std::error_code ec;
        if (!pin.content.empty() &&
            fs::exists(fs::symlink_status(plugin::store_dir(env.store, pin), ec))) {
            out += pin.name + " " + short_id(pin.commit) + " already installed\n";
            continue; // hashed and loaded by check_together
        }
        Fetched fetched = fetch_tree(env, pin.git, pin.commit);
        if (pin.content.empty()) {
            pin.content = fetched.content;
            migrated = true;
        } else if (fetched.content != pin.content) {
            throw other_bytes(pin, fetched.content);
        }
        staged.push_back(std::make_unique<Staged>(env, pin.git + "@" + short_id(pin.commit),
                                                  std::move(fetched), OtherEngine::keep));
        if (!staged.back()->refused().has_value() && staged.back()->name() != pin.name) {
            throw core::PluginError((env.root / "ulsp.lock").generic_string(),
                                    "[plugin." + pin.name + "] pins a plugin named '" +
                                        staged.back()->name() + "'",
                                    "run `ulsp plugin remove " + pin.name +
                                        "` and install it again; do not edit ulsp.lock by hand");
        }
        out += pin.name + " " + short_id(pin.commit) + " fetched\n";
    }
    const std::string warnings = check_together(env, lock, staged);
    commit(env, lock, staged, migrated);
    if (migrated) {
        out += "ulsp.lock rewritten as version 2\n";
    }
    out += warnings;
    return out.empty() ? "ulsp.lock pins no plugins\n" : out;
}

std::string update_plugins(const PluginEnv& env, std::string_view name) {
    const Lease lease(env);
    Lockfile lock = required_lock(env);
    refuse_unmigrated(lock);
    std::vector<LockedPlugin*> targets;
    if (name.empty()) {
        for (LockedPlugin& pin : lock.plugins) {
            targets.push_back(&pin);
        }
    } else {
        targets.push_back(&required_pin(lock, name));
    }
    StagedList staged;
    std::string out;
    for (LockedPlugin* pin : targets) {
        if (plugin::is_commit_id(pin->ref)) {
            out += pin->name + " is pinned to a commit; `ulsp plugin install " + pin->git +
                   "@<ref>` moves it\n";
            continue;
        }
        Fetched fetched = fetch_tree(env, pin->git, pin->ref);
        if (fetched.commit == pin->commit) {
            if (fetched.content != pin->content) {
                throw other_bytes(*pin, fetched.content);
            }
            out +=
                pin->name + " is up to date at " + pin->ref + " (" + short_id(pin->commit) + ")\n";
            continue;
        }
        const std::string origin = pin->git + "@" + short_id(fetched.commit);
        staged.push_back(std::make_unique<Staged>(env, origin, std::move(fetched)));
        const Staged& tree = *staged.back();
        if (tree.name() != pin->name) {
            throw core::PluginError(origin,
                                    "the plugin is now named '" + tree.name() +
                                        "', ulsp.lock pins it as '" + pin->name + "'",
                                    "run `ulsp plugin remove " + pin->name +
                                        "` and install it again under its new name");
        }
        out += "updated " + pin->name + " to " + tree.version() + " at " + pin->ref + " (" +
               short_id(pin->commit) + " -> " + short_id(tree.commit()) + ")\n";
        pin->commit = tree.commit();
        pin->content = tree.content();
    }
    if (staged.empty()) {
        for (const LockedPlugin& pin : lock.plugins) {
            if (const auto why = engine_refused(env, pin)) {
                out += not_loaded(pin, why->problem(), why->fix());
            }
        }
    } else {
        const std::string warnings = check_together(env, lock, staged);
        commit(env, lock, staged, true);
        out += warnings;
    }
    return out.empty() ? "ulsp.lock pins no plugins\n" : out;
}

std::string remove_plugin(const PluginEnv& env, std::string_view name) {
    const Lease lease(env);
    Lockfile lock = required_lock(env);
    refuse_unmigrated(lock);
    const LockedPlugin& pin = required_pin(lock, name);
    lock.plugins.erase(lock.plugins.begin() + (&pin - lock.plugins.data()));
    commit(env, lock, {}, true);
    return "removed " + std::string(name) + " from ulsp.lock\n";
}

std::vector<PinnedPlugin> pinned_plugins(const PluginEnv& env) {
    const Lockfile lock = read_lock(env).value_or(Lockfile{});
    std::vector<PinnedPlugin> out;
    for (const LockedPlugin& pin : lock.plugins) {
        std::string state = "unmigrated";
        if (!pin.content.empty()) {
            const fs::path dir = plugin::store_dir(env.store, pin);
            std::error_code ec;
            state = "missing";
            if (fs::exists(fs::symlink_status(dir, ec))) {
                try {
                    state = content_hash(read_tree(dir)) != pin.content ? "modified"
                            : engine_refused(env, pin).has_value()      ? "refused"
                                                                        : "installed";
                } catch (const core::IntegrityError&) {
                    state = "modified";
                }
            }
        }
        out.push_back({pin, std::move(state)});
    }
    return out;
}

std::string list_plugins(const PluginEnv& env) {
    std::string out;
    for (const auto& [pin, state] : pinned_plugins(env)) {
        out += pin.name + "  " + pin.ref + "  " + short_id(pin.commit) + "  " + state + "  " +
               pin.git + "\n";
    }
    return out.empty() ? "ulsp.lock pins no plugins\n" : out;
}

} // namespace ulsp::install
