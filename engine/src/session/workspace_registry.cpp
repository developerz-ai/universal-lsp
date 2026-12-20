#include "engine/session/workspace_registry.hpp"

#include "analysis/official_languages.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/heap.hpp"
#include "engine/crash/crash.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <future>
#include <optional>
#include <system_error>
#include <utility>

namespace ulsp::plugin {

/// Official rows first, in their original order: their Language objects carry
/// the same id and extractor-version bytes as the builtin registry. A plugin
/// with an official id replaces that row; a plugin with its own id is added
/// beside it, distinguished by both ids in its version.
std::shared_ptr<const analysis::parse::LanguageRegistry>
build_language_registry(const std::shared_ptr<const plugin::Registry>& plugins) {
    std::vector<analysis::parse::LanguageSpec> specs;
    if (plugins) {
        for (const auto& row : analysis::official_rows()) {
            const bool replaced = std::ranges::any_of(plugins->plugins(), [&](const auto& p) {
                return !p.manifest.languages.empty() && p.manifest.languages.front().id == row.id;
            });
            if (!replaced) {
                specs.push_back(analysis::official_language(row).spec);
            }
        }
        for (const auto& plugin : plugins->plugins()) {
            if (!plugin.manifest.languages.empty()) {
                specs.push_back(analysis::parse::LanguageRegistry::spec_from_plugin(plugin));
            }
        }
    } else {
        for (const auto& row : analysis::official_rows()) {
            specs.push_back(analysis::official_language(row).spec);
        }
    }
    return std::make_shared<const analysis::parse::LanguageRegistry>(std::move(specs));
}

std::shared_ptr<const analysis::parse::LanguageRegistry>
load_locked_registry(const std::filesystem::path& workspace_root,
                     const std::filesystem::path& store, const LoadOptions& options) {
    return build_language_registry(load_locked_plugin_registry(workspace_root, store, options));
}

} // namespace ulsp::plugin

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

/// Builds the workspace's registry from its own ulsp.lock. A workspace without
/// a lockfile keeps the process-wide fallback (null), so builtin-only hosts
/// pay nothing for plugin discovery.
std::shared_ptr<const analysis::parse::LanguageRegistry>
registry_for(const RegistryOptions& options, const fs::path& root) {
    if (options.plugin_store.empty()) {
        return {};
    }
    return plugin::load_locked_registry(root, options.plugin_store, options.plugin_load);
}

} // namespace

Lease::Lease(std::shared_ptr<WorkspaceHost> host) : host_(std::move(host)) {
    host_->attach();
}

Lease::~Lease() {
    if (host_) {
        host_->detach();
    }
}

Lease& Lease::operator=(Lease&& other) noexcept {
    Lease(std::move(other)).host_.swap(host_);
    return *this;
}

WorkspaceRegistry::WorkspaceRegistry(RegistryOptions options) : options_(std::move(options)) {
    options_.host.slots = std::make_shared<IndexSlots>(options_.concurrent_indexes);
}

WorkspaceRegistry::~WorkspaceRegistry() {
    std::map<fs::path, std::shared_ptr<WorkspaceHost>> hosts;
    {
        const std::scoped_lock lock(mutex_);
        hosts.swap(hosts_);
    }
    hosts.clear(); // each host joins its thread, checkpointing when it writes
}

Lease WorkspaceRegistry::acquire(const fs::path& root) {
    std::error_code ec;
    fs::path real = fs::canonical(root, ec);
    if (ec || !fs::is_directory(real, ec)) {
        throw core::ConfigError("session::WorkspaceRegistry",
                                "workspace '" + root.string() + "' is not a directory",
                                "pass an existing directory as projectPath (or start the session "
                                "inside the repository)");
    }
    std::shared_ptr<WorkspaceHost> host;
    {
        const std::scoped_lock lock(mutex_);
        auto& slot = hosts_[real];
        if (!slot) {
            HostOptions host_options = options_.host;
            host_options.registry = registry_for(options_, real);
            if (!options_.plugin_store.empty()) {
                // The host only knows *that* it may reload; the registry owns
                // the store and load options, so no new type crosses into it.
                host_options.reload_registry = [this, real] {
                    return plugin::load_locked_registry(real, options_.plugin_store,
                                                        options_.plugin_load);
                };
            }
            slot = std::make_shared<WorkspaceHost>(real, std::move(host_options));
        }
        host = slot;
    }
    return Lease(std::move(host));
}

std::shared_ptr<WorkspaceHost> WorkspaceRegistry::find(const fs::path& root) const {
    std::error_code ec;
    const fs::path real = fs::canonical(root, ec);
    const std::scoped_lock lock(mutex_);
    const auto it = hosts_.find(ec ? root : real);
    return it == hosts_.end() ? nullptr : it->second;
}

std::vector<std::shared_ptr<WorkspaceHost>> WorkspaceRegistry::hosts() const {
    const std::scoped_lock lock(mutex_);
    std::vector<std::shared_ptr<WorkspaceHost>> out;
    out.reserve(hosts_.size());
    for (const auto& [root, host] : hosts_) {
        out.push_back(host);
    }
    return out;
}

std::size_t WorkspaceRegistry::tick(bool wait) {
    const auto all = hosts();
    for (const auto& host : all) {
        host->reap(false);
        if (!options_.plugin_store.empty()) {
            host->reload_lockfile();
        }
    }
    const auto now = options_.host.clock->now();
    std::vector<std::size_t> victims;
    std::vector<std::future<void>> done;
    std::vector<EvictionCandidate> loaded;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const WorkspaceHost& host = *all[i];
        if (!host.loaded()) {
            continue;
        }
        loaded_seen_ = true;
        const auto used = host.last_used();
        const bool left = host.sessions() == 0 && now - host.detached_at() >= options_.grace &&
                          now - used >= options_.grace;
        if (left || now - used >= options_.idle) {
            victims.push_back(i);
            done.push_back(all[i]->evict_unless_used_since(used));
            continue;
        }
        loaded.push_back({i, host.memory_bytes(), used, host.sessions()});
    }
    for (const std::size_t i : choose_evictions(std::move(loaded), options_.memory_budget)) {
        victims.push_back(i);
        done.push_back(all[i]->evict());
    }
    if (wait) {
        for (auto& d : done) {
            d.get();
        }
        for (const std::size_t i : victims) {
            all[i]->reap(true);
        }
    }
    if (loaded_seen_ && !any_loaded()) {
        loaded_seen_ = false;
        drop_queries(options_.host); // nothing parses until something loads
        core::release_free_heap();
    }
    return victims.size();
}

std::size_t WorkspaceRegistry::sessions() const {
    std::size_t total = 0;
    for (const auto& host : hosts()) {
        total += host->sessions();
    }
    return total;
}

std::uint64_t WorkspaceRegistry::unloads() const {
    std::uint64_t total = 0;
    for (const auto& host : hosts()) {
        total += host->unloads();
    }
    return total;
}

bool WorkspaceRegistry::any_loaded() const {
    return std::ranges::any_of(
        hosts(), [](const auto& host) { return host->loaded() || host->has_thread(); });
}

bool WorkspaceRegistry::idle() const {
    return sessions() == 0 && !any_loaded();
}

RegistryJanitor::RegistryJanitor(WorkspaceRegistry& registry, std::chrono::milliseconds every)
    : thread_([this, &registry, every](const std::stop_token& stop) {
          const crash::ThreadScope thread("workspace janitor");
          std::unique_lock lock(mutex_);
          while (!wake_.wait_for(lock, stop, every, [] { return false; })) {
              if (stop.stop_requested()) {
                  return;
              }
              lock.unlock();
              registry.tick(); // an eviction's own failure is logged by the host
              lock.lock();
          }
      }) {}

} // namespace ulsp::session
