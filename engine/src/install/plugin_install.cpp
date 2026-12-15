#include "engine/install/plugin_install.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "engine/update/archive.hpp"
#include "install/config_lease.hpp"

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

std::string short_id(std::string_view commit) {
    return std::string(commit.substr(0, 12));
}

void replace_all(std::string& text, std::string_view from, std::string_view to) {
    for (std::size_t at = text.find(from); at != std::string::npos;
         at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
}

const fs::path& created(const fs::path& dir) {
    if (const std::error_code ec = core::create_private_directories(dir)) {
        throw core::IoError(seam,
                            "cannot create " + dir.generic_string() + " (" + ec.message() + ")",
                            "check the permissions of the cache directory");
    }
    return dir;
}

/// One mutating command per project at a time: two that read the same
/// ulsp.lock would each write it back without the other's pin.
class Lease {
public:
    explicit Lease(const PluginEnv& env)
        : lease_(created(plugin_lease_path(env).parent_path()) / plugin_lease_path(env).filename(),
                 ConfigLease::Mode::client) {
        if (!lease_.valid()) {
            throw core::ConfigError(seam,
                                    "another `ulsp plugin` command is changing " +
                                        (env.root / "ulsp.lock").generic_string(),
                                    "wait for it to finish, then run this again");
        }
    }

private:
    ConfigLease lease_;
};

LockedPlugin* find(Lockfile& lock, std::string_view name) {
    const auto it = std::find_if(lock.plugins.begin(), lock.plugins.end(),
                                 [&](const LockedPlugin& p) { return p.name == name; });
    return it == lock.plugins.end() ? nullptr : &*it;
}

Lockfile required_lock(const PluginEnv& env) {
    std::optional<Lockfile> lock = plugin::load_lockfile(env.root);
    if (!lock.has_value()) {
        throw core::ConfigError(seam, "there is no ulsp.lock in " + env.root.generic_string(),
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
            throw core::ConfigError(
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

struct Fetched {
    std::string commit;
    std::string content;
    std::vector<TreeFile> files;
};

/// The forge's archive of `ref`, with the commit it was cut from.
Fetched fetch_tree(const PluginEnv& env, const std::string& git, const std::string& ref) {
    const std::string url = archive_url(git, ref);
    core::Result<std::string> body = env.fetch(url);
    if (!body) {
        throw core::IoError(seam, "cannot fetch " + url + ": " + body.error().problem(),
                            body.error().fix());
    }
    core::Result<std::string> tar = update::gunzip(body.value(), max_tree_bytes);
    if (!tar) {
        throw core::IntegrityError(seam, url + " is not a gzip tarball: " + tar.error().problem(),
                                   "check that the URL names a repository on a supported forge "
                                   "(docs/plugins/distribution.md)");
    }
    PluginTree tree = read_plugin_archive(tar.value());
    const bool by_commit = plugin::is_commit_id(ref);
    if (tree.commit.empty() && by_commit) {
        tree.commit = ref;
    }
    if (!plugin::is_commit_id(tree.commit)) {
        throw core::IntegrityError(seam, url + " does not say which commit it was cut from",
                                   "this forge's archives carry no commit id; pin a full commit: "
                                   "`ulsp plugin install " +
                                       git + "@<40 hex digits>`");
    }
    if (by_commit && tree.commit != ref) {
        throw core::IntegrityError(seam,
                                   url + " was cut from commit " + tree.commit + ", not " + ref,
                                   "the forge answered with another commit; do not install it");
    }
    std::string content = content_hash(tree.files);
    return {std::move(tree.commit), std::move(content), std::move(tree.files)};
}

void verify_stored(const fs::path& dir, const std::string& content) {
    if (const std::string actual = content_hash(read_tree(dir)); actual != content) {
        throw core::IntegrityError(seam,
                                   "the plugin store's " + dir.generic_string() + " holds " +
                                       actual + ", not the " + content + " it is named for",
                                   "it was edited after install; delete that directory and run "
                                   "`ulsp plugin install`");
    }
}

/// A fetched tree in a staging directory of the store, loaded the way the
/// daemon will load it. Leaves the store untouched unless `publish` runs.
class Staged {
public:
    Staged(const PluginEnv& env, std::string origin, Fetched fetched)
        : origin_(std::move(origin)), fetched_(std::move(fetched)),
          staging_(created(env.store), ".stage-"), tree_(staging_.path() / "tree") {
        if (std::none_of(fetched_.files.begin(), fetched_.files.end(),
                         [](const TreeFile& f) { return f.path == "plugin.lua"; })) {
            throw core::PluginError(origin_, "the repository has no plugin.lua at its root",
                                    "a plugin repository is one plugin directory "
                                    "(docs/plugins/distribution.md)");
        }
        write_tree(tree_, fetched_.files);
        // What reached the disk is what gets pinned: a filesystem that merged
        // two of the archive's names would otherwise publish a tree that can
        // never hash to its pin again.
        if (content_hash(read_tree(tree_)) != fetched_.content) {
            throw core::IntegrityError(seam,
                                       origin_ + ": the files written to " +
                                           tree_.generic_string() + " are not the archive's files",
                                       "this filesystem cannot hold the plugin's file names "
                                       "apart; report the plugin's file list");
        }
        try {
            report_ = plugin::check_plugin_dir(tree_, env.options);
            plugin_ = plugin::load_plugin_dir(tree_, env.options);
        } catch (const core::PluginError& e) {
            // Name the source, not a staging directory that is about to vanish.
            std::string where = e.seam();
            std::string problem = e.problem();
            replace_all(where, tree_.generic_string(), origin_);
            replace_all(problem, tree_.generic_string(), origin_);
            throw core::PluginError(where, problem, e.fix());
        }
        plugin_->origin = origin_;
    }

    const std::string& name() const noexcept { return report_.name; }

    const std::string& version() const noexcept { return report_.version; }

    const std::string& commit() const noexcept { return fetched_.commit; }

    const std::string& content() const noexcept { return fetched_.content; }

    const plugin::Plugin& plugin() const {
        if (!plugin_.has_value()) {
            throw core::PluginError(origin_, "the staged plugin was read before it was loaded",
                                    "load() the staged tree before asking for its plugin");
        }
        return *plugin_;
    }

    /// Moves the tree into `store` in one rename; one already there must be the same bytes.
    void publish(const fs::path& store) const {
        const fs::path dest = store / fetched_.content.substr(fetched_.content.find(':') + 1);
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(dest, ec))) {
            fs::rename(tree_, dest, ec);
            if (!ec) {
                return;
            }
            std::error_code again;
            if (!fs::exists(fs::symlink_status(dest, again))) { // else: published meanwhile
                throw core::IoError(seam,
                                    "cannot move the plugin into " + dest.generic_string() + " (" +
                                        ec.message() + ")",
                                    "check the permissions of the plugin store");
            }
        }
        verify_stored(dest, fetched_.content);
    }

private:
    std::string origin_;
    Fetched fetched_;
    core::PrivateDir staging_;
    fs::path tree_;
    plugin::CheckReport report_;
    std::optional<plugin::Plugin> plugin_;
};

using StagedList = std::vector<std::unique_ptr<Staged>>;

/// Loads the whole set `lock` would pin — each staged tree as staged, every
/// other pin from the store, verified against its hash — beside the official
/// plugins, once each. Throws what a clash, a missing pin or an edited store throws.
void check_together(const PluginEnv& env, const Lockfile& lock, const StagedList& staged) {
    const std::string lockfile = (env.root / "ulsp.lock").generic_string();
    std::vector<plugin::Plugin> all = plugin::load_official_plugins(env.options);
    for (const LockedPlugin& pin : lock.plugins) {
        const auto it = std::find_if(staged.begin(), staged.end(),
                                     [&](const auto& s) { return s->name() == pin.name; });
        all.push_back(it != staged.end()
                          ? (*it)->plugin()
                          : plugin::load_stored_plugin(env.store, pin, env.options, lockfile));
    }
    const plugin::Registry clash_check(std::move(all), env.options.budget);
}

/// Steps 4-6 of plugin_install.hpp: stage the lockfile, publish, rename.
void commit(const PluginEnv& env, const Lockfile& lock, const StagedList& staged,
            bool write_lockfile) {
    std::optional<LockWrite> next;
    if (write_lockfile) {
        next.emplace(env.root, lock);
    }
    for (const auto& tree : staged) {
        tree->publish(env.store);
    }
    if (next.has_value()) {
        next->commit();
    }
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
    std::error_code ec;
    const fs::path root = fs::weakly_canonical(env.root, ec);
    constexpr std::string_view digits = "0123456789abcdef";
    std::uint64_t hash = core::hash64((ec ? env.root : root).generic_string());
    std::string name(16, '0');
    for (std::size_t i = 16; i-- > 0; hash >>= 4U) {
        name[i] = digits[hash & 0xFU];
    }
    return env.store / ".locks" / name;
}

std::string install_plugin(const PluginEnv& env, const PluginSource& source) {
    const Lease lease(env);
    Lockfile lock = plugin::load_lockfile(env.root).value_or(Lockfile{});
    refuse_unmigrated(lock);
    StagedList staged;
    Fetched fetched = fetch_tree(env, source.git, source.ref);
    const std::string origin = source.git + "@" + short_id(fetched.commit);
    staged.push_back(std::make_unique<Staged>(env, origin, std::move(fetched)));
    const Staged& tree = *staged.front();
    LockedPlugin pin{tree.name(), source.git, source.ref, tree.commit(), tree.content()};
    std::string was = "new";
    if (LockedPlugin* old = find(lock, pin.name)) {
        if (old->git != source.git) {
            throw core::ConfigError(
                seam, "ulsp.lock already pins a plugin named '" + pin.name + "' from " + old->git,
                "run `ulsp plugin remove " + pin.name + "` first if this repository replaces it");
        }
        if (old->commit == pin.commit && old->content != pin.content) {
            throw other_bytes(*old, pin.content);
        }
        was = old->commit == pin.commit ? "unchanged" : "was " + short_id(old->commit);
        *old = pin;
    } else {
        lock.plugins.push_back(pin);
    }
    check_together(env, lock, staged);
    commit(env, lock, staged, true);
    return "installed " + pin.name + " " + tree.version() + " from " + pin.git + " at " + pin.ref +
           " (" + short_id(pin.commit) + ", " + was + ")\n";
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
                                                  std::move(fetched)));
        if (staged.back()->name() != pin.name) {
            throw core::PluginError((env.root / "ulsp.lock").generic_string(),
                                    "[plugin." + pin.name + "] pins a plugin named '" +
                                        staged.back()->name() + "'",
                                    "run `ulsp plugin remove " + pin.name +
                                        "` and install it again; do not edit ulsp.lock by hand");
        }
        out += pin.name + " " + short_id(pin.commit) + " fetched\n";
    }
    check_together(env, lock, staged);
    commit(env, lock, staged, migrated);
    if (migrated) {
        out += "ulsp.lock rewritten as version 2\n";
    }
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
    if (!staged.empty()) {
        check_together(env, lock, staged);
        commit(env, lock, staged, true);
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

std::string list_plugins(const PluginEnv& env) {
    const Lockfile lock = plugin::load_lockfile(env.root).value_or(Lockfile{});
    std::string out;
    for (const LockedPlugin& pin : lock.plugins) {
        std::string state = "unmigrated";
        if (!pin.content.empty()) {
            const fs::path dir = plugin::store_dir(env.store, pin);
            std::error_code ec;
            state = "missing";
            if (fs::exists(fs::symlink_status(dir, ec))) {
                try {
                    state = content_hash(read_tree(dir)) == pin.content ? "installed" : "modified";
                } catch (const core::IntegrityError&) {
                    state = "modified";
                }
            }
        }
        out += pin.name + "  " + pin.ref + "  " + short_id(pin.commit) + "  " + state + "  " +
               pin.git + "\n";
    }
    return out.empty() ? "ulsp.lock pins no plugins\n" : out;
}

} // namespace ulsp::install
