// Every workspace a process hosts, keyed by realpath root (ADR 0015). A
// workspace is created by the first request that names its root — there is no
// registration step — and shared by every session that names the same root.
//
// Sessions hold a `Lease`; a workspace with none is kept for `grace` and then
// evicted (checkpointed, heap dropped, entry kept so `status` still lists it
// and the next request reloads it warm), and after a day without one its entry
// goes too. One no request used for `idle` goes
// the same way with its sessions still attached. `tick` also enforces the
// global memory budget, least recently used first.
//
// The registry's mutex guards the map only — never held across indexing,
// loading or any call into a host that can wait — so two workspaces never wait on each other.
#ifndef ULSP_ENGINE_SESSION_WORKSPACE_REGISTRY_HPP
#define ULSP_ENGINE_SESSION_WORKSPACE_REGISTRY_HPP

#include "engine/session/memory_budget.hpp"
#include "engine/session/workspace_host.hpp"

#include <chrono>
#include <condition_variable>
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
    std::chrono::milliseconds grace{std::chrono::minutes{10}};
    /// How long a workspace no client request names stays loaded, sessions
    /// attached or not (docs/engine/daemon.md, "Idle offload").
    std::chrono::milliseconds idle{std::chrono::hours{1}};
    /// How many workspaces index in bulk at a time (index_slots.hpp).
    std::size_t concurrent_indexes = IndexSlots::default_count;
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
    /// How long an evicted workspace that no session has stays listed: worktrees come and go, and
    /// a daemon may live for weeks.
    static constexpr std::chrono::hours listed_for{24};

    explicit WorkspaceRegistry(RegistryOptions options);
    /// Stops every host (each checkpoints when it writes).
    ~WorkspaceRegistry();
    WorkspaceRegistry(const WorkspaceRegistry&) = delete;
    WorkspaceRegistry& operator=(const WorkspaceRegistry&) = delete;
    WorkspaceRegistry(WorkspaceRegistry&&) = delete;
    WorkspaceRegistry& operator=(WorkspaceRegistry&&) = delete;

    /// The workspace at `root` (canonicalised here), created on first use.
    /// Throws ConfigError when `root` is not an existing directory, or is one that no
    /// client means as a project (cache::no_project_in).
    Lease acquire(const std::filesystem::path& root);

    /// The host for `root` if one exists (no lease taken).
    std::shared_ptr<WorkspaceHost> find(const std::filesystem::path& root) const;

    /// Every host, sorted by root.
    std::vector<std::shared_ptr<WorkspaceHost>> hosts() const;

    /// Forgets what nobody had for `listed_for`, joins host threads that exited, evicts what
    /// outlived its grace period or sat idle, then what the budget cannot hold. Once nothing is
    /// loaded any more, drops the compiled queries too. Returns the evictions it started; `wait`
    /// blocks until they are done and their threads joined. One thread calls it.
    std::size_t tick(bool wait = false);

    /// Sessions attached over all workspaces.
    std::size_t sessions() const;

    /// Unloads so far, over all workspaces, the forgotten ones too: it only grows.
    std::uint64_t unloads() const;

    /// Some workspace is loaded, or its host thread still runs.
    bool any_loaded() const;

    /// No session attached, nothing loaded, no host thread: the process could exit.
    bool idle() const;

    const RegistryOptions& options() const noexcept { return options_; }

private:
    void forget_unused();
    /// The host of a canonical root; null when there is none.
    std::shared_ptr<WorkspaceHost> hosted(const std::filesystem::path& real) const;

    RegistryOptions options_;
    /// `tick` saw something loaded and has not cleaned up after it yet.
    bool loaded_seen_ = false;
    /// Guards `hosts_` and `forgotten_unloads_` only: never held over the disk, for
    /// the daemon's I/O thread takes it.
    mutable std::mutex mutex_;
    std::map<std::filesystem::path, std::shared_ptr<WorkspaceHost>> hosts_;
    std::uint64_t forgotten_unloads_ = 0;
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
