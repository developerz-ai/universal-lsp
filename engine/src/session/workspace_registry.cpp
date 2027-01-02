#include "engine/session/workspace_registry.hpp"

#include "engine/cache/workspace_root.hpp"
#include "engine/core/heap.hpp"
#include "engine/crash/crash.hpp"

#include <algorithm>
#include <future>
#include <iterator>
#include <system_error>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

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
    if (auto known = hosted(real)) {
        return Lease(std::move(known));
    }
    if (const auto refused = cache::no_project_in(real, options_.host.cache_env)) {
        throw core::ConfigError("session::WorkspaceRegistry", refused->problem, refused->fix);
    }
    // Reads the disk, so not under the lock: every session's requests and the
    // daemon's I/O thread take it. Of two made at once, the first one in is kept.
    auto host = std::make_shared<WorkspaceHost>(real, options_.host);
    {
        const std::scoped_lock lock(mutex_);
        host = hosts_.try_emplace(std::move(real), host).first->second;
    }
    return Lease(std::move(host));
}

std::shared_ptr<WorkspaceHost> WorkspaceRegistry::hosted(const fs::path& real) const {
    const std::scoped_lock lock(mutex_);
    const auto it = hosts_.find(real);
    return it == hosts_.end() ? nullptr : it->second;
}

std::shared_ptr<WorkspaceHost> WorkspaceRegistry::find(const fs::path& root) const {
    std::error_code ec;
    const fs::path real = fs::canonical(root, ec);
    return hosted(ec ? root : real);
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

void WorkspaceRegistry::forget_unused() {
    const auto now = options_.host.clock->now();
    std::vector<std::shared_ptr<WorkspaceHost>> forgotten; // destroyed without the lock
    const std::scoped_lock lock(mutex_);
    for (auto it = hosts_.begin(); it != hosts_.end();) {
        std::shared_ptr<WorkspaceHost>& host = it->second;
        // The one reference there is: no session has it, and whoever wants it waits for the lock.
        const bool unused = host.use_count() == 1 && !host->loaded() &&
                            now - std::max(host->last_used(), host->detached_at()) >= listed_for;
        if (unused) {
            forgotten_unloads_ += host->unloads();
            forgotten.push_back(std::move(host));
        }
        it = unused ? hosts_.erase(it) : std::next(it);
    }
}

std::size_t WorkspaceRegistry::tick(bool wait) {
    forget_unused();
    const auto all = hosts();
    for (const auto& host : all) {
        host->reap(false);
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
    const std::scoped_lock lock(mutex_);
    std::uint64_t total = forgotten_unloads_;
    for (const auto& [root, host] : hosts_) {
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
