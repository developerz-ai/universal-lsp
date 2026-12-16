// Every workspace a process hosts, keyed by realpath root (ADR 0015). A
// workspace is created by the first request that names its root — there is no
// registration step — and shared by every session that names the same root.
//
// Sessions hold a `Lease`; a workspace with none is kept for `grace` and then
// evicted (checkpointed, heap dropped, entry kept so `status` still lists it
// and the next request reloads it warm). One no request used for `idle` goes
// the same way with its sessions still attached. `tick` also enforces the
// global memory budget, least recently used first.
//
// The registry's mutex guards the map only — never held across indexing,
// loading or any call into a host — so two workspaces never wait on each other.
#ifndef ULSP_ENGINE_SESSION_WORKSPACE_REGISTRY_HPP
#define ULSP_ENGINE_SESSION_WORKSPACE_REGISTRY_HPP

#include "engine/session/memory_budget.hpp"
#include "engine/session/workspace_host.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ulsp::session {

struct RegistryOptions {
    HostOptions host;
    /// Bytes over all loaded workspaces (memory_budget.hpp).
    std::uint64_t memory_budget = max_default_budget;
    /// How long a workspace with no session stays loaded.
    std::chrono::milliseconds grace{std::chrono::minutes{5}};
    /// How long a workspace no client request names stays loaded, sessions
    /// attached or not (docs/engine/daemon.md, "Idle offload").
    std::chrono::milliseconds idle{std::chrono::hours{1}};
    /// At most this many cold hosts may load their index at once. Zero means
    /// no cap (the non-daemon path). A host with a request waiting on it is
    /// admitted before a background-only host.
    std::size_t max_cold_indexes{2};
};

/// A session's claim on one workspace; releasing it starts the grace period.
class Lease {
public:
    Lease() = default;
    explicit Lease(std::shared_ptr<WorkspaceHost> host);
    ~Lease();
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    Lease(Lease&& other) noexcept = default;
    Lease& operator=(Lease&& other) noexcept;

    WorkspaceHost& host() const noexcept { return *host_; }

    explicit operator bool() const noexcept { return host_ != nullptr; }

private:
    std::shared_ptr<WorkspaceHost> host_;
};

class WorkspaceRegistry {
public:
    explicit WorkspaceRegistry(RegistryOptions options);
    /// Stops every host (each checkpoints when it writes).
    ~WorkspaceRegistry();
    WorkspaceRegistry(const WorkspaceRegistry&) = delete;
    WorkspaceRegistry& operator=(const WorkspaceRegistry&) = delete;
    WorkspaceRegistry(WorkspaceRegistry&&) = delete;
    WorkspaceRegistry& operator=(WorkspaceRegistry&&) = delete;

    /// The workspace at `root` (canonicalised here), created on first use.
    /// Throws ConfigError when `root` is not an existing directory.
    Lease acquire(const std::filesystem::path& root);

    /// The host for `root` if one exists (no lease taken).
    std::shared_ptr<WorkspaceHost> find(const std::filesystem::path& root) const;

    /// Every host, sorted by root.
    std::vector<std::shared_ptr<WorkspaceHost>> hosts() const;

    /// Joins host threads that exited, admits cold hosts up to the concurrency
    /// cap, evicts what outlived its grace period or sat idle, then what the
    /// budget cannot hold. Once nothing is loaded any more, drops the compiled
    /// queries too. Returns the evictions it started; `wait` blocks until they
    /// are done and their threads joined. One thread calls it.
    std::size_t tick(bool wait = false);

    /// Sessions attached over all workspaces.
    std::size_t sessions() const;

    /// Unloads so far, over all workspaces.
    std::uint64_t unloads() const;

    /// Some workspace is loaded, or its host thread still runs.
    bool any_loaded() const;

    /// No session attached, nothing loaded, no host thread: the process could exit.
    bool idle() const;

    const RegistryOptions& options() const noexcept { return options_; }

    /// Cold hosts currently loading under the cap.
    std::size_t cold_indexes_in_flight() const;

    /// If a cold host may start loading, remember it and return true.
    /// `WorkspaceHost` calls this before starting a thread; a blocked request
    /// stays queued until a slot frees and the next tick retries it. Slots are
    /// weak: a slot never keeps an evicted host alive, and one released by a
    /// host that could not start is reused by the next tick.
    bool admit_cold_index(const std::shared_ptr<WorkspaceHost>& host);

private:
    /// Reaps slots whose hosts finished loading or lost their thread.
    void reap_cold_indexes();
    RegistryOptions options_;
    /// `tick` saw something loaded and has not cleaned up after it yet.
    bool loaded_seen_ = false;
    mutable std::mutex mutex_;
    std::map<std::filesystem::path, std::shared_ptr<WorkspaceHost>> hosts_;
    std::vector<std::weak_ptr<WorkspaceHost>> cold_indexes_;
};

/// Calls `registry.tick()` every `every` on a thread of its own until destroyed.
class RegistryJanitor {
public:
    RegistryJanitor(WorkspaceRegistry& registry, std::chrono::milliseconds every);
    ~RegistryJanitor() = default;
    RegistryJanitor(const RegistryJanitor&) = delete;
    RegistryJanitor& operator=(const RegistryJanitor&) = delete;
    RegistryJanitor(RegistryJanitor&&) = delete;
    RegistryJanitor& operator=(RegistryJanitor&&) = delete;

private:
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::jthread thread_; // last: stopped before the rest dies
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_WORKSPACE_REGISTRY_HPP
