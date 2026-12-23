#include "install/plugin_stage.hpp"

#include "analysis/parse/plugin_languages.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/update/archive.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

constexpr const char* seam = "ulsp plugin";

void replace_all(std::string& text, std::string_view from, std::string_view to) {
    for (std::size_t at = text.find(from); at != std::string::npos;
         at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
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

} // namespace

std::string short_id(std::string_view commit) {
    return std::string(commit.substr(0, 12));
}

const fs::path& created_dir(const fs::path& dir) {
    if (const std::error_code ec = core::create_private_directories(dir)) {
        throw core::IoError(seam,
                            "cannot create " + dir.generic_string() + " (" + ec.message() + ")",
                            "check the permissions of its parent directory");
    }
    return dir;
}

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

// `fetched` is a parameter, not a member: its file buffers die with this call.
Staged::Staged(const PluginEnv& env, std::string origin, Fetched fetched, OtherEngine other)
    : origin_(std::move(origin)), commit_(std::move(fetched.commit)),
      content_(std::move(fetched.content)), staging_(created_dir(env.store), ".stage-"),
      tree_(staging_.path() / "tree") {
    if (std::none_of(fetched.files.begin(), fetched.files.end(),
                     [](const TreeFile& f) { return f.path == "plugin.lua"; })) {
        throw core::PluginError(origin_, "the repository has no plugin.lua at its root",
                                "a plugin repository is one plugin directory "
                                "(docs/plugins/distribution.md)");
    }
    write_tree(tree_, fetched.files);
    // What reached the disk is what gets pinned: a filesystem that merged two
    // of the archive's names would otherwise publish a tree that can never
    // hash to its pin again.
    if (content_hash(read_tree(tree_)) != content_) {
        throw core::IntegrityError(seam,
                                   origin_ + ": the files written to " + tree_.generic_string() +
                                       " are not the archive's files",
                                   "this filesystem cannot hold the plugin's file names apart; "
                                   "report the plugin's file list");
    }
    // Name the source, not a staging directory that is about to vanish.
    const auto from_origin = [this](std::string text) {
        replace_all(text, tree_.generic_string(), origin_);
        return text;
    };
    try {
        report_ = plugin::check_plugin_dir(tree_, env.options);
        plugin_ = plugin::load_plugin_dir(tree_, env.options);
        plugin_->origin = origin_;
        analysis::parse::check_queries(*plugin_);
    } catch (const plugin::EngineRefused& e) {
        refused_.emplace(from_origin(e.seam()), from_origin(e.problem()), e.fix());
        if (other == OtherEngine::refuse) {
            throw plugin::EngineRefused(*refused_);
        }
    } catch (const core::Error& e) {
        if (e.code() == core::ErrorCode::config) { // a query's: it names the language alone
            throw core::PluginError(origin_, e.problem(), e.fix());
        }
        if (e.code() != core::ErrorCode::plugin) {
            throw;
        }
        throw core::PluginError(from_origin(e.seam()), from_origin(e.problem()), e.fix());
    }
}

const plugin::Plugin& Staged::plugin() const {
    if (!plugin_.has_value()) {
        throw core::InvariantError("install::Staged::plugin", "no plugin was loaded",
                                   "the constructor loads it or throws; this is a bug");
    }
    return *plugin_;
}

fs::path Staged::destination(const fs::path& store) const {
    return store / content_.substr(content_.find(':') + 1);
}

void Staged::check_destination(const fs::path& store) const {
    const fs::path dest = destination(store);
    std::error_code ec;
    if (fs::exists(fs::symlink_status(dest, ec))) {
        verify_stored(dest, content_);
    }
}

void Staged::publish(const fs::path& store) const {
    const fs::path dest = destination(store);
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
    verify_stored(dest, content_);
}

} // namespace ulsp::install
