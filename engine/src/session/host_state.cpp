// The half of WorkspaceHost any thread may call: what it reports (state, role,
// use, sessions, the published snapshot) and its audit log. The host thread and
// the work it does are workspace_host.cpp.
#include "analysis/parse/language_registry.hpp"
#include "engine/cache/location.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "engine/session/workspace_host.hpp"

#include <atomic>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ulsp::session {
namespace {

/// Set once LanguageRegistry::builtin() has returned in this process.
std::atomic<bool> builtin_languages_built{false};

/// One registry and one plugin selector per workspace: the selector is this
/// workspace's own, so an installed plugin's language id cannot leak into
/// another one. `official` holds the shared plugin table for as long as any
/// workspace is resident: letting it expire while a workspace lives makes the
/// next resolution load plugin Lua twice.
struct WorkspacePlugins {
    std::shared_ptr<const std::vector<plugin::Plugin>> official;
    std::unique_ptr<plugin::Registry> selectors;
    std::shared_ptr<const analysis::parse::LanguageRegistry> languages;
};

std::mutex plugin_mutex;
std::unordered_map<std::string, WorkspacePlugins> plugin_by_workspace;

plugin::LoadOptions load_options() {
    plugin::LoadOptions options;
    for (const analysis::Grammar& grammar : analysis::grammars()) {
        options.official_grammars.emplace_back(grammar.id);
    }
    return options;
}

/// #324 moved the official plugin table out of analysis/. The replacement is
/// loaded once per process and shared by every resident workspace, matching the
/// old analysis::official_plugins() lifetime contract.
const std::shared_ptr<const std::vector<plugin::Plugin>>& shared_official_plugins() {
    static const auto table = std::make_shared<const std::vector<plugin::Plugin>>(
        plugin::load_official_plugins(load_options()));
    return table;
}

std::int64_t ticks(std::chrono::steady_clock::time_point t) noexcept {
    return t.time_since_epoch().count();
}

std::chrono::steady_clock::time_point from_ticks(std::int64_t n) noexcept {
    return std::chrono::steady_clock::time_point{std::chrono::steady_clock::duration{n}};
}

} // namespace

std::string_view to_string(HostState state) noexcept {
    switch (state) {
    case HostState::cold:
        return "cold";
    case HostState::indexing:
        return "indexing";
    case HostState::warm:
        return "warm";
    case HostState::evicted:
        return "evicted";
    }
    return "cold";
}

std::string_view to_string(CacheRole role) noexcept {
    switch (role) {
    case CacheRole::none:
        return "none";
    case CacheRole::writer:
        return "writer";
    case CacheRole::reader:
        return "reader";
    }
    return "none";
}

const analysis::parse::LanguageRegistry& languages(const HostOptions& options) {
    if (options.registry != nullptr) {
        return *options.registry;
    }
    const auto& builtin = analysis::parse::LanguageRegistry::builtin();
    builtin_languages_built.store(true);
    return builtin;
}

const WorkspacePlugins& plugins_for(const std::filesystem::path& root,
                                    const std::filesystem::path& store) {
    const std::string key = root.string() + '\0' + store.string();
    const std::scoped_lock lock(plugin_mutex);
    if (auto it = plugin_by_workspace.find(key); it != plugin_by_workspace.end()) {
        return it->second;
    }

    // One shared load of the official set process-wide; per-workspace selectors
    // and registries. Holding the shared table keeps every resident workspace on
    // the same plugin Lua state.
    const auto official = shared_official_plugins();
    std::vector<plugin::Plugin> all = *official;
    auto installed = plugin::load_locked_plugins(root, store, load_options());
    all.insert(all.end(), std::make_move_iterator(installed.begin()),
               std::make_move_iterator(installed.end()));

    std::vector<analysis::parse::LanguageSpec> specs;
    for (const auto& p : all) {
        const auto* grammar_ref = std::get_if<plugin::OfficialGrammar>(&p.manifest.grammar);
        if (grammar_ref == nullptr) {
            throw core::ConfigError("session::plugins_for",
                                    "plugin '" + p.origin + "' uses a community grammar",
                                    "install a plugin backed by a compiled-in grammar");
        }
        const analysis::Grammar* grammar = analysis::find_grammar(grammar_ref->id);
        if (grammar == nullptr) {
            throw core::ConfigError("session::plugins_for",
                                    "plugin '" + p.origin + "' names unknown grammar '" +
                                        grammar_ref->id + "'",
                                    "use a grammar compiled into this binary");
        }
        for (const auto& lang : p.manifest.languages) {
            specs.push_back(analysis::parse::language_spec(p, grammar, lang));
        }
    }

    WorkspacePlugins entry;
    entry.official = official;
    entry.selectors = std::make_unique<plugin::Registry>(std::move(all));
    entry.languages = std::make_shared<const analysis::parse::LanguageRegistry>(std::move(specs));
    return plugin_by_workspace.emplace(key, std::move(entry)).first->second;
}

const analysis::parse::LanguageRegistry& languages_for(const std::filesystem::path& root,
                                                       const std::filesystem::path& store) {
    return *plugins_for(root, store).languages;
}

std::optional<plugin::LanguageMatch> plugin_for_language(const std::filesystem::path& root,
                                                         const std::filesystem::path& store,
                                                         std::string_view id) {
    return plugins_for(root, store).selectors->for_language(id);
}

void drop_queries(const HostOptions& options) noexcept {
    if (options.registry != nullptr) {
        options.registry->drop_queries();
    } else if (builtin_languages_built.load()) {
        analysis::parse::LanguageRegistry::builtin().drop_queries(); // built: cannot throw
    }
}

void WorkspaceHost::touch() noexcept {
    last_used_ns_.store(ticks(options_.clock->now()));
}

std::chrono::steady_clock::time_point WorkspaceHost::last_used() const noexcept {
    return from_ticks(last_used_ns_.load());
}

std::chrono::steady_clock::time_point WorkspaceHost::detached_at() const noexcept {
    return from_ticks(detached_ns_.load());
}

void WorkspaceHost::attach() noexcept {
    sessions_.fetch_add(1);
    touch();
}

void WorkspaceHost::detach() noexcept {
    detached_ns_.store(ticks(options_.clock->now()));
    sessions_.fetch_sub(1);
}

HostStatus WorkspaceHost::status() const {
    const std::scoped_lock lock(status_mutex_);
    HostStatus out = status_;
    out.state = state_.load();
    out.sessions = sessions_.load();
    out.memory_bytes = memory_.load();
    out.last_used = last_used();
    return out;
}

WatchHealth watch_health_of(const workspace::Workspace* ws) {
    WatchHealth out;
    if (ws == nullptr) {
        return out;
    }
    const workspace::WorkspaceStatus& status = ws->status();
    out.degraded = status.watch == workspace::WorkspaceStatus::Watch::degraded;
    out.reason = status.degraded_reason;
    out.too_large = status.skipped_too_large;
    out.binary = status.skipped_binary;
    out.symlinks_skipped = status.symlinks_skipped;
    out.unreadable = status.problems.size();
    for (const auto& [path, file] : ws->skipped()) {
        if (out.skipped.size() == WatchHealth::listed) {
            break;
        }
        out.skipped.emplace_back(path, workspace::skip_reason(file));
    }
    return out;
}

indexer::SnapshotPtr WorkspaceHost::latest() const {
    const std::scoped_lock lock(status_mutex_);
    return latest_;
}

void WorkspaceHost::audit(const std::string& line) {
    const std::scoped_lock lock(audit_mutex_);
    if (!audit_log_) {
        cache::ensure_private_dir(cache_dir_);
        core::LogConfig config;
        config.file = cache_dir_ / cache::log_file;
        audit_log_ = std::make_unique<core::Logger>(config, *options_.clock);
    }
    audit_log_->log(core::LogLevel::info, "audit " + line);
}

} // namespace ulsp::session
