#include "engine/session/session.hpp"

#include "engine/index/index_stats.hpp"
#include "engine/render/text_frame.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/version.h"

#include <system_error>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

std::string seconds_since(std::chrono::steady_clock::time_point then,
                          std::chrono::steady_clock::time_point now) {
    return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(now - then).count());
}

/// A loaded workspace's index: freshness, counts, files per language, and
/// the files whose extraction failed (indexer::index_stats, shared with the CLI).
std::string index_lines(const indexer::IndexSnapshot& snap,
                        const analysis::parse::LanguageRegistry& languages) {
    constexpr std::size_t listed = 10;
    const auto stats = indexer::index_stats(snap, languages);
    std::string out = "  index: " + render::freshness(snap.status()) + "\n" +
                      "  symbols: " + std::to_string(stats.symbols) + "\n" +
                      "  edges: " + std::to_string(stats.edges) + "\n" +
                      "  parse_errors: " + std::to_string(stats.parse_errors) + "\n" +
                      "  unparsed: " + std::to_string(stats.unparsed) + "\n" +
                      "  failed: " + std::to_string(stats.failed) + "\n" + "  languages:\n";
    for (const auto& [name, l] : stats.languages) {
        out += "    " + name + ": " + std::to_string(l.files) + " files, " +
               std::to_string(l.symbols) + " symbols, " + std::to_string(l.parse_errors) +
               " with parse errors, " + std::to_string(l.unparsed) + " not parsed, " +
               std::to_string(l.failed) + " failed" +
               (l.level.empty() ? "" : ", level " + std::string(l.level)) + "\n";
    }
    if (!stats.failures.empty()) {
        out += "  failed_files:\n";
        for (std::size_t i = 0; i < stats.failures.size() && i < listed; ++i) {
            out += "    " + stats.failures[i].path + ": " + stats.failures[i].reason + "\n";
        }
        if (stats.failures.size() > listed) {
            out += "    +" + std::to_string(stats.failures.size() - listed) + " more\n";
        }
    }
    return out;
}

/// The watcher's health and what the walk left out, each with its reason:
/// a degraded watch or a skipped file is never only a missing answer.
std::string watch_lines(std::string_view kind, const WatchHealth& watch) {
    std::string out =
        "  watch: " + std::string(kind) + (watch.degraded ? ", degraded" : ", ok") + "\n";
    if (watch.degraded) {
        out += "  watch_problem: " + watch.reason + "\n";
    }
    out += "  skipped: " + std::to_string(watch.too_large + watch.binary) + " files (" +
           std::to_string(watch.too_large) + " over the size limit, " +
           std::to_string(watch.binary) + " binary), " + std::to_string(watch.symlinks_skipped) +
           " symlinks, " + std::to_string(watch.unreadable) + " unreadable\n";
    if (!watch.skipped.empty()) {
        out += "  skipped_files:\n";
        for (const auto& [path, reason] : watch.skipped) {
            out += "    ";
            out += path;
            out += ": ";
            out += reason;
            out += '\n';
        }
        const std::size_t total = watch.too_large + watch.binary;
        if (total > watch.skipped.size()) {
            out += "    +" + std::to_string(total - watch.skipped.size()) + " more\n";
        }
    }
    return out;
}

} // namespace

Session::Session(WorkspaceRegistry& registry, fs::path default_root, const ProcessInfo& process)
    : registry_(registry), process_(process), default_root_(std::move(default_root)) {}

fs::path Session::named_root(std::string_view project_path) const {
    if (project_path.empty()) {
        return default_root();
    }
    fs::path named(project_path);
    return named.is_relative() ? default_root() / named : named;
}

WorkspaceHost& Session::workspace(std::string_view project_path) {
    const fs::path root = named_root(project_path);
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
        out += watch_lines(host->watch_kind(), s.watch);
        if (!s.problem.empty()) {
            out += "  problem: " + s.problem + "\n";
        }
        if (const auto snap = host->latest()) {
            out += index_lines(*snap, snap->languages());
        }
    }
    return out;
}

} // namespace ulsp::session
