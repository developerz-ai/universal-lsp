#include "engine/session/workspace_registry.hpp"

#include "engine/core/heap.hpp"

#include <algorithm>
#include <future>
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

WorkspaceRegistry::WorkspaceRegistry(RegistryOptions options) : options_(std::move(options)) {}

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
            slot = std::make_shared<WorkspaceHost>(real, options_.host);
            if (options_.max_cold_indexes != 0) {
                std::weak_ptr<WorkspaceHost> weak = slot;
                slot->set_cold_admission([this, weak] {
                    if (auto candidate = weak.lock()) {
                        return admit_cold_index(candidate);
                    }
                    return false;
                });
            }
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

std::size_t WorkspaceRegistry::cold_indexes_in_flight() const {
    const std::scoped_lock lock(mutex_);
    return cold_indexes_.size();
}

void WorkspaceRegistry::reap_cold_indexes() {
    // Called with mutex_ held. A slot lasts until the host finishes loading.
    // A host whose thread never started keeps its slot only until its next
    // post retries; admit_cold_index() replaces the slot for that same host.
    std::erase_if(cold_indexes_, [](const std::weak_ptr<WorkspaceHost>& slot) {
        const auto host = slot.lock();
        return !host || host->loaded();
    });
}

bool WorkspaceRegistry::admit_cold_index(const std::shared_ptr<WorkspaceHost>& host) {
    // Never call has_thread() here: WorkspaceHost::post() invokes the
    // admission callback while holding its queue mutex.
    if (!host || host->loaded()) {
        return false;
    }
    const std::scoped_lock lock(mutex_);
    reap_cold_indexes();
    const auto already = std::ranges::find_if(
        cold_indexes_, [&host](const auto& slot) { return slot.lock() == host; });
    if (already != cold_indexes_.end()) {
        // The same host is retrying: its previous attempt could not start a
        // thread, so its old slot is stale. Re-admit it under the same slot.
        return true;
    }
    if (options_.max_cold_indexes != 0 && cold_indexes_.size() >= options_.max_cold_indexes) {
        return false;
    }
    cold_indexes_.emplace_back(host);
    return true;
}

std::size_t WorkspaceRegistry::tick(bool wait) {
    const auto all = hosts();
    for (const auto& host : all) {
        host->reap(false);
    }
    {
        const std::scoped_lock lock(mutex_);
        reap_cold_indexes();
    }
    // Requests first: a host waiting on an answer outranks background loads.
    std::vector<std::shared_ptr<WorkspaceHost>> cold;
    for (const auto& host : all) {
        if (!host->loaded() && host->waiting_request()) {
            cold.push_back(host);
        }
    }
    for (const auto& host : all) {
        if (!host->loaded() && !host->waiting_request()) {
            cold.push_back(host);
        }
    }
    for (const auto& host : cold) {
        if (!admit_cold_index(host)) {
            continue;
        }
        // A queued request races with load(): both are work items on the
        // same host thread. Only start one when there is no thread yet.
        if (!host->has_thread()) {
            host->load();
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
        const bool left = host.sessions() == 0 && now - host.detached_at() >= options_.grace;
        const bool idle = now - host.last_interaction() >= options_.idle;
        if (left || idle) {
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
