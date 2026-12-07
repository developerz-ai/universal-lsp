#include "engine/session/session.hpp"

#include "engine/session/memory_budget.hpp"
#include "engine/version.h"

#include <system_error>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

constexpr std::chrono::milliseconds retry_after{1000};

std::string seconds_since(std::chrono::steady_clock::time_point then,
                          std::chrono::steady_clock::time_point now) {
    return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(now - then).count());
}

} // namespace

Session::Session(WorkspaceRegistry& registry, fs::path default_root, const ProcessInfo& process)
    : registry_(registry), process_(process), default_root_(std::move(default_root)) {}

WorkspaceHost& Session::workspace(std::string_view project_path) {
    fs::path root = default_root();
    if (!project_path.empty()) {
        fs::path named(project_path);
        root = named.is_relative() ? root / named : named;
    }
    std::error_code ec;
    const fs::path real = fs::canonical(root, ec);
    const std::scoped_lock lock(mutex_);
    if (!ec) {
        if (const auto it = leases_.find(real); it != leases_.end()) {
            return it->second.host();
        }
    }
    Lease lease = registry_.acquire(root); // throws ConfigError for a non-directory
    WorkspaceHost& host = lease.host();
    leases_.emplace(host.root(), std::move(lease));
    return host;
}

void Session::set_default_root(fs::path root) {
    const std::scoped_lock lock(mutex_);
    default_root_ = std::move(root);
}

fs::path Session::default_root() const {
    const std::scoped_lock lock(mutex_);
    return default_root_;
}

std::string render_status(const WorkspaceRegistry& registry, const ProcessInfo& process) {
    const auto now = process.clock->now();
    const auto hosts = registry.hosts();
    const std::string uptime = seconds_since(process.started, now);
    std::string out = "status: ok\nsummary: ulsp " + std::string(version_string()) + " (" +
                      process.mode + ", pid " + std::to_string(process.pid) + "), up " + uptime +
                      "s, " + std::to_string(hosts.size()) + " workspace(s), " +
                      std::to_string(registry.sessions()) + " session(s)\n";
    out += "version: " + std::string(version_string()) + "\n";
    out += "uptime_s: " + uptime + "\n";
    out += "mode: " + process.mode + "\n";
    out += "pid: " + std::to_string(process.pid) + "\n";
    out += "memory_budget: " + std::to_string(registry.options().memory_budget) + "\n";
    if (const auto memory = process_memory()) {
        out += "anon_rss: " + std::to_string(memory->anon_rss) + "\n";
        out += "mapped_rss: " + std::to_string(memory->mapped_rss) + "\n";
    }
    out += "workspaces: " + std::to_string(hosts.size()) + "\n";
    for (const auto& host : hosts) {
        const HostStatus s = host->status();
        out += "- root: " + s.root + "\n";
        out += "  state: " + std::string(to_string(s.state)) + "\n";
        out += "  cache_role: " + std::string(to_string(s.role)) + "\n";
        out += "  files_done: " + std::to_string(s.files_done) + "\n";
        out += "  files_pending: " + std::to_string(s.files_pending) + "\n";
        out += "  complete: " + std::string(s.complete ? "true" : "false") + "\n";
        out += "  memory_bytes: " + std::to_string(s.memory_bytes) + "\n";
        out += "  sessions: " + std::to_string(s.sessions) + "\n";
        out += "  last_used_s: " + seconds_since(s.last_used, now) + "\n";
        out += "  epoch: " + std::to_string(s.epoch) + "\n";
        out += "  reloads: " + std::to_string(s.reloads) + "\n";
        out += "  cache_dir: " + s.cache_dir + "\n";
        if (!s.problem.empty()) {
            out += "  problem: " + s.problem + "\n";
        }
    }
    return out;
}

std::string completeness(const indexer::IndexSnapshot& snap, bool timed_out) {
    const auto& status = snap.status();
    const bool complete = status.reconciled && status.pending.empty() && !timed_out;
    std::string out = "pending_files: " + std::to_string(status.pending.size()) + "\n" +
                      "complete: " + (complete ? "true" : "false") + "\n";
    if (timed_out) {
        out += "retry_after_ms: " + std::to_string(retry_after.count()) + "\n";
    }
    return out;
}

} // namespace ulsp::session
