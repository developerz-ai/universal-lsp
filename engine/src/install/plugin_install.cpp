#include "engine/install/plugin_install.hpp"

#include "engine/core/private_dir.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "engine/update/archive.hpp"

#include <algorithm>
#include <fstream>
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

LockedPlugin& required_pin(Lockfile& lock, std::string_view name) {
    if (LockedPlugin* pin = find(lock, name)) {
        return *pin;
    }
    throw core::ConfigError(seam, "ulsp.lock pins no plugin named '" + std::string(name) + "'",
                            "`ulsp plugin list` shows the names");
}

/// Staged beside the file in a directory of our own, then renamed over it.
void write_lock(const fs::path& root, const Lockfile& lock) {
    const std::string text = plugin::render_lockfile(lock);
    const core::PrivateDir staging(root, ".ulsp-lock-");
    const fs::path staged = staging.path() / "ulsp.lock";
    std::ofstream out(staged, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) {
        throw core::IoError(seam, "cannot write " + staged.generic_string(),
                            "check the disk space and permissions of the project root");
    }
    staging.replace(staged.filename(), staged.filename());
}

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
    /// `pins`: the project's other plugins; those in the store join the clash check.
    Staged(const PluginEnv& env, const std::string& origin, const Fetched& fetched,
           const Lockfile& pins)
        : staging_(created(env.store), ".stage-"), tree_(staging_.path() / "tree") {
        if (std::none_of(fetched.files.begin(), fetched.files.end(),
                         [](const TreeFile& f) { return f.path == "plugin.lua"; })) {
            throw core::PluginError(origin, "the repository has no plugin.lua at its root",
                                    "a plugin repository is one plugin directory "
                                    "(docs/plugins/distribution.md)");
        }
        write_tree(tree_, fetched.files);
        try {
            report_ = plugin::check_plugin_dir(tree_, env.options);
            std::vector<plugin::Plugin> all = plugin::load_official_plugins(env.options);
            for (const LockedPlugin& pin : pins.plugins) {
                const fs::path dir = plugin::store_dir(env.store, pin);
                std::error_code ec;
                if (pin.name != report_.name && fs::is_regular_file(dir / "plugin.lua", ec)) {
                    all.push_back(plugin::load_plugin_dir(dir, env.options));
                }
            }
            all.push_back(plugin::load_plugin_dir(tree_, env.options));
            const plugin::Registry clash_check(std::move(all), env.options.budget);
        } catch (const core::PluginError& e) {
            // Name the source, not a staging directory that is about to vanish.
            std::string where = e.seam();
            std::string problem = e.problem();
            replace_all(where, tree_.generic_string(), origin);
            replace_all(problem, tree_.generic_string(), origin);
            throw core::PluginError(where, problem, e.fix());
        }
    }

    const plugin::CheckReport& report() const noexcept { return report_; }

    /// Moves the tree to `dest` in one rename; one already there must be the same bytes.
    void publish(const fs::path& dest, const std::string& content) const {
        std::error_code ec;
        if (!fs::exists(dest, ec)) {
            fs::rename(tree_, dest, ec);
            if (!ec) {
                return;
            }
            if (!fs::exists(dest)) { // else another install published it meanwhile
                throw core::IoError(seam,
                                    "cannot move the plugin into " + dest.generic_string() + " (" +
                                        ec.message() + ")",
                                    "check the permissions of the plugin store");
            }
        }
        verify_stored(dest, content);
    }

private:
    static const fs::path& created(const fs::path& store) {
        if (const std::error_code ec = core::create_private_directories(store)) {
            throw core::IoError(seam,
                                "cannot create the plugin store " + store.generic_string() + " (" +
                                    ec.message() + ")",
                                "check the permissions of the cache directory");
        }
        return store;
    }

    core::PrivateDir staging_;
    fs::path tree_;
    plugin::CheckReport report_;
};

} // namespace

std::string install_plugin(const PluginEnv& env, const PluginSource& source) {
    Lockfile lock = plugin::load_lockfile(env.root).value_or(Lockfile{});
    const Fetched fetched = fetch_tree(env, source.git, source.ref);
    const Staged staged(env, source.git + "@" + short_id(fetched.commit), fetched, lock);
    const std::string& name = staged.report().name;
    LockedPlugin pin{name, source.git, source.ref, fetched.commit, fetched.content};
    std::string was = "new";
    if (LockedPlugin* old = find(lock, name)) {
        if (old->git != source.git) {
            throw core::ConfigError(
                seam, "ulsp.lock already pins a plugin named '" + name + "' from " + old->git,
                "run `ulsp plugin remove " + name + "` first if this repository replaces it");
        }
        was = old->commit == pin.commit ? "unchanged" : "was " + short_id(old->commit);
        *old = pin;
    } else {
        lock.plugins.push_back(pin);
    }
    staged.publish(plugin::store_dir(env.store, pin), pin.content);
    write_lock(env.root, lock);
    return "installed " + name + " " + staged.report().version + " from " + pin.git + " at " +
           pin.ref + " (" + short_id(pin.commit) + ", " + was + ")\n";
}

std::string restore_plugins(const PluginEnv& env) {
    const Lockfile lock = required_lock(env);
    std::string out;
    for (const LockedPlugin& pin : lock.plugins) {
        const fs::path dir = plugin::store_dir(env.store, pin);
        std::error_code ec;
        if (fs::exists(dir, ec)) {
            verify_stored(dir, pin.content);
            out += pin.name + " " + short_id(pin.commit) + " already installed\n";
            continue;
        }
        const Fetched fetched = fetch_tree(env, pin.git, pin.commit);
        if (fetched.content != pin.content) {
            throw core::IntegrityError(
                seam,
                pin.name + ": " + pin.git + " at " + pin.commit + " has content " +
                    fetched.content + ", ulsp.lock pins " + pin.content,
                "the forge serves other files for this commit than were pinned, or ulsp.lock was "
                "edited; nothing was installed. If the source is trusted, `ulsp plugin remove " +
                    pin.name + "` and install it again");
        }
        const Staged staged(env, pin.git + "@" + short_id(pin.commit), fetched, lock);
        if (staged.report().name != pin.name) {
            throw core::PluginError((env.root / "ulsp.lock").generic_string(),
                                    "[plugin." + pin.name + "] pins a plugin named '" +
                                        staged.report().name + "'",
                                    "run `ulsp plugin remove " + pin.name +
                                        "` and install it again; do not edit ulsp.lock by hand");
        }
        staged.publish(dir, pin.content);
        out += pin.name + " " + short_id(pin.commit) + " fetched\n";
    }
    return out.empty() ? "ulsp.lock pins no plugins\n" : out;
}

std::string update_plugins(const PluginEnv& env, std::string_view name) {
    Lockfile lock = required_lock(env);
    std::vector<LockedPlugin*> targets;
    if (name.empty()) {
        for (LockedPlugin& pin : lock.plugins) {
            targets.push_back(&pin);
        }
    } else {
        targets.push_back(&required_pin(lock, name));
    }
    std::string out;
    bool moved = false;
    for (LockedPlugin* pin : targets) {
        if (plugin::is_commit_id(pin->ref)) {
            out += pin->name + " is pinned to a commit; `ulsp plugin install " + pin->git +
                   "@<ref>` moves it\n";
            continue;
        }
        const Fetched fetched = fetch_tree(env, pin->git, pin->ref);
        if (fetched.commit == pin->commit && fetched.content == pin->content) {
            out +=
                pin->name + " is up to date at " + pin->ref + " (" + short_id(pin->commit) + ")\n";
            continue;
        }
        if (fetched.commit == pin->commit) {
            throw core::IntegrityError(seam,
                                       pin->name + ": " + pin->git + " at " + pin->commit +
                                           " has content " + fetched.content + ", ulsp.lock pins " +
                                           pin->content,
                                       "the same commit now serves other files; do not update "
                                       "until the plugin's author explains it");
        }
        const Staged staged(env, pin->git + "@" + short_id(fetched.commit), fetched, lock);
        if (staged.report().name != pin->name) {
            throw core::PluginError(pin->git + "@" + short_id(fetched.commit),
                                    "the plugin is now named '" + staged.report().name +
                                        "', ulsp.lock pins it as '" + pin->name + "'",
                                    "run `ulsp plugin remove " + pin->name +
                                        "` and install it again under its new name");
        }
        const std::string before = short_id(pin->commit);
        pin->commit = fetched.commit;
        pin->content = fetched.content;
        staged.publish(plugin::store_dir(env.store, *pin), pin->content);
        out += "updated " + pin->name + " to " + staged.report().version + " at " + pin->ref +
               " (" + before + " -> " + short_id(pin->commit) + ")\n";
        moved = true;
    }
    if (moved) {
        write_lock(env.root, lock);
    }
    return out.empty() ? "ulsp.lock pins no plugins\n" : out;
}

std::string remove_plugin(const PluginEnv& env, std::string_view name) {
    Lockfile lock = required_lock(env);
    const LockedPlugin& pin = required_pin(lock, name);
    lock.plugins.erase(lock.plugins.begin() + (&pin - lock.plugins.data()));
    write_lock(env.root, lock);
    return "removed " + std::string(name) + " from ulsp.lock\n";
}

std::string list_plugins(const PluginEnv& env) {
    const Lockfile lock = plugin::load_lockfile(env.root).value_or(Lockfile{});
    std::string out;
    for (const LockedPlugin& pin : lock.plugins) {
        const fs::path dir = plugin::store_dir(env.store, pin);
        std::error_code ec;
        std::string state = "missing";
        if (fs::exists(dir, ec)) {
            try {
                state = content_hash(read_tree(dir)) == pin.content ? "installed" : "modified";
            } catch (const core::IntegrityError&) {
                state = "modified";
            }
        }
        out += pin.name + "  " + pin.ref + "  " + short_id(pin.commit) + "  " + state + "  " +
               pin.git + "\n";
    }
    return out.empty() ? "ulsp.lock pins no plugins\n" : out;
}

} // namespace ulsp::install
