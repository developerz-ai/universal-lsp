#include "engine/session/session.hpp"

#include "engine/render/text_frame.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/version.h"

#include <map>
#include <system_error>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

std::string seconds_since(std::chrono::steady_clock::time_point then,
                          std::chrono::steady_clock::time_point now) {
    return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(now - then).count());
}

/// A loaded workspace's index: freshness, counts, files per language.
std::string index_lines(const indexer::IndexSnapshot& snap) {
    struct Lang {
        std::size_t files = 0;
        std::size_t errors = 0;
        std::size_t unparsed = 0;
    };

    std::map<std::string, Lang> langs;
    for (const auto& rec : snap.files()) {
        auto& l = langs[rec->extracted ? rec->extracted->facts.language : "config"];
        ++l.files;
        if (rec->extracted && rec->extracted->facts.syntax_errors) {
            ++l.errors;
        }
        if (rec->extracted && rec->extracted->facts.unparsed) {
            ++l.unparsed;
        }
    }
    std::string out = "  index: " + render::freshness(snap.status()) + "\n" +
                      "  symbols: " + std::to_string(snap.symbol_count()) + "\n" +
                      "  edges: " + std::to_string(snap.graph().edge_count()) + "\n" +
                      "  languages:\n";
    for (const auto& [name, l] : langs) {
        out += "    " + name + ": " + std::to_string(l.files) + " files, " +
               std::to_string(l.errors) + " with parse errors, " + std::to_string(l.unparsed) +
               " not parsed\n";
    }
    return out;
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
        out += "  watch: " + std::string(host->watch_kind()) + "\n";
        if (!s.problem.empty()) {
            out += "  problem: " + s.problem + "\n";
        }
        if (const auto snap = host->latest()) {
            out += index_lines(*snap);
        }
    }
    return out;
}

} // namespace ulsp::session
