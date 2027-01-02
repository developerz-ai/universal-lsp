#include "engine/session/session.hpp"

#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/units.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/render/left_out.hpp"
#include "engine/render/stats.hpp"
#include "engine/render/text_frame.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/version.h"

#include <ranges>
#include <system_error>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

std::chrono::seconds seconds_between(std::chrono::steady_clock::time_point then,
                                     std::chrono::steady_clock::time_point now) {
    return std::chrono::duration_cast<std::chrono::seconds>(now - then);
}

/// `files` with their reasons under `heading`, the first ten; "" for none.
std::string unread_lines(std::string_view heading, const std::vector<indexer::UnreadFile>& files) {
    constexpr std::size_t listed = 10;
    if (files.empty()) {
        return {};
    }
    std::string out = "  " + std::string(heading) + ":\n";
    for (const auto& file : files | std::views::take(listed)) {
        out += "    " + file.path + ": " + file.reason + "\n";
    }
    if (files.size() > listed) {
        out += "    +" + std::to_string(files.size() - listed) + " more\n";
    }
    return out;
}

/// A loaded workspace's index: freshness, counts, files per language, and the files that were not
/// read (indexer::index_stats, shared with the CLI).
std::string index_lines(const indexer::IndexSnapshot& snap,
                        const analysis::parse::LanguageRegistry& languages) {
    const auto stats = indexer::index_stats(snap, languages);
    const auto some = [](std::size_t n, std::string_view what) {
        return n == 0 ? std::string() : ", " + std::to_string(n) + " " + std::string(what);
    };
    std::string out = "  index: " + render::freshness(snap.status()) + "\n" +
                      "  symbols: " + core::count_text(stats.symbols) + "\n" +
                      "  edges: " + core::count_text(stats.edges) + "\n" +
                      "  parse_errors: " + std::to_string(stats.parse_errors) + "\n" +
                      "  unparsed: " + std::to_string(stats.unparsed) + "\n" +
                      "  failed: " + std::to_string(stats.failed) + "\n" + "  languages:\n";
    for (const auto& [name, l] : stats.languages) {
        out += "    " + name + ": " + core::count_text(l.files) + " " +
               core::plural(l.files, "file") + ", " + core::count_text(l.symbols) + " " +
               core::plural(l.symbols, "symbol") + some(l.parse_errors, "with parse errors") +
               some(l.unparsed, "not parsed") + some(l.failed, "failed") +
               (l.tier.empty() ? "" : ", tier " + std::string(l.tier)) + "\n";
    }
    out +=
        unread_lines("failed_files", stats.failures) + unread_lines("unparsed_files", stats.unread);
    if (const auto& left_out = snap.status().left_out; left_out != nullptr && !left_out->empty()) {
        out += "  left_out: (`[index]` lines for ulsp.toml bring one back)\n" +
               render::left_out_lines(*left_out, "    ");
    }
    if (const auto& unreadable = snap.status().unreadable; unreadable != nullptr) {
        out += unread_lines("unreadable_paths", *unreadable);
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

/// What `status` says of the process, `workspaces` the last of it.
std::string process_lines(const WorkspaceRegistry& registry, const ProcessInfo& process,
                          std::size_t workspaces) {
    const std::string uptime =
        core::elapsed_text(seconds_between(process.started, process.clock->now()));
    std::string out = "status: ok\nsummary: ulsp " + std::string(version_string()) + " (" +
                      process.mode + ", pid " + std::to_string(process.pid) + "), up " + uptime +
                      ", " + core::counted(workspaces, "workspace") + ", " +
                      core::counted(registry.sessions(), "session") + "\n";
    out += "version: " + std::string(version_string()) + "\n";
    out += "uptime: " + uptime + "\n";
    out += "mode: " + process.mode + "\n";
    out += "pid: " + std::to_string(process.pid) + "\n";
    out += "memory_budget: " + core::size_text(registry.options().memory_budget) + "\n";
    if (const auto memory = process_memory()) {
        out += "anon_rss: " + core::size_text(memory->anon_rss) + "\n";
        out += "mapped_rss: " + core::size_text(memory->mapped_rss) + "\n";
    }
    return out + "workspaces: " + std::to_string(workspaces) + "\n";
}

/// All that there is to say of a workspace.
std::string workspace_lines(const WorkspaceHost& host, std::chrono::steady_clock::time_point now) {
    const HostStatus s = host.status();
    std::string out = "- root: " + s.root + "\n";
    out += "  state: " + std::string(to_string(s.state)) + "\n";
    out += "  cache_role: " + std::string(to_string(s.role)) + "\n";
    out += "  files_done: " + core::count_text(s.files_done) + "\n";
    out += "  files_pending: " + core::count_text(s.files_pending) + "\n";
    out += "  complete: " + std::string(s.complete ? "true" : "false") + "\n";
    out += "  memory: " + core::size_text(s.memory_bytes) + "\n";
    out += "  sessions: " + std::to_string(s.sessions) + "\n";
    out += "  last_used: " + core::elapsed_text(seconds_between(s.last_used, now)) + " ago\n";
    out += "  epoch: " + std::to_string(s.epoch) + "\n";
    out += "  reloads: " + std::to_string(s.reloads) + "\n";
    out += "  cache_dir: " + s.cache_dir + "\n";
    out += watch_lines(host.watch_kind(), s.watch);
    if (!s.problem.empty()) {
        out += "  problem: " + s.problem + "\n";
    }
    if (const auto snap = host.latest()) {
        out += index_lines(*snap, snap->languages());
    }
    return out;
}

/// One that a session has nothing to do with: how it is, and what is wrong with it.
std::string workspace_line(const HostStatus& s) {
    return "- " + s.root + ": " + std::string(to_string(s.state)) + ", " +
           core::count_text(s.files_done) + " " + core::plural(s.files_done, "file") + ", " +
           core::count_text(s.files_pending) + " pending, epoch " + std::to_string(s.epoch) + ", " +
           core::size_text(s.memory_bytes) +
           (s.watch.degraded ? "; watch degraded: " + s.watch.reason : "") +
           (s.problem.empty() ? "" : "; problem: " + s.problem) + "\n";
}

} // namespace

Session::Session(WorkspaceRegistry& registry, fs::path cwd, const ProcessInfo& process)
    : registry_(registry), process_(process), cwd_(std::move(cwd)) {}

fs::path Session::named_root(std::string_view project_path) const {
    return project_path.empty() ? cwd_ : cwd_ / core::path_from_utf8(project_path);
}

const cache::WorkspaceRoot& Session::own_root() {
    own_root_found_.call([this] { own_root_ = cache::workspace_root_of(cwd_); });
    return own_root_;
}

WorkspaceHost& Session::workspace(std::string_view project_path) {
    const fs::path root = project_path.empty() ? own_root().root : named_root(project_path);
    std::error_code ec;
    const fs::path real = fs::canonical(root, ec);
    if (!ec) {
        const std::scoped_lock lock(mutex_);
        if (const auto it = leases_.find(real); it != leases_.end()) {
            return it->second.host();
        }
    }
    // Not under the lock: it reads the disk, and the session's calls about other
    // workspaces take that. Throws ConfigError for a non-directory.
    Lease lease = registry_.acquire(root);
    const fs::path& leased = lease.host().root();
    const std::scoped_lock lock(mutex_);
    return leases_.try_emplace(leased, std::move(lease)).first->second.host();
}

bool Session::asks(const fs::path& root) {
    if (root == own_root().root) {
        return true;
    }
    const std::scoped_lock lock(mutex_);
    return leases_.contains(root);
}

std::string render_status(const WorkspaceRegistry& registry, const ProcessInfo& process,
                          const WorkspaceHost* only) {
    const auto hosts = registry.hosts();
    std::string out = process_lines(registry, process, hosts.size());
    for (const auto& host : hosts) {
        if (only == nullptr || host.get() == only) {
            out += workspace_lines(*host, process.clock->now());
        }
    }
    return out;
}

std::string render_status(Session& session) {
    const ProcessInfo& process = session.process();
    const auto hosts = session.registry().hosts();
    std::string out = process_lines(session.registry(), process, hosts.size());
    std::string others;
    std::size_t count = 0;
    for (const auto& host : hosts) {
        if (session.asks(host->root())) {
            out += workspace_lines(*host, process.clock->now());
        } else {
            others += workspace_line(host->status());
            ++count;
        }
    }
    if (count != 0) {
        out += "others: " + std::to_string(count) +
               ", a line for each. All of one: `status` with its `projectPath`" +
               (process.mode == "daemon" ? "; of every one: `ulsp daemon status`" : "") + "\n" +
               others;
    }
    return out;
}

void set_status(const WorkspaceRegistry& registry, const ProcessInfo& process, rpc::MutDoc& doc,
                rpc::MutVal data) {
    const auto now = process.clock->now();
    const auto seconds = [&](std::chrono::steady_clock::time_point then) {
        return doc.integer(std::chrono::duration_cast<std::chrono::seconds>(now - then).count());
    };
    const auto count = [&](rpc::MutVal into, std::string_view key, std::uint64_t n) {
        doc.set(into, key, doc.integer(static_cast<std::int64_t>(n)));
    };
    doc.set(data, "version", doc.string(version_string()));
    doc.set(data, "uptime_s", seconds(process.started));
    doc.set(data, "mode", doc.string(process.mode));
    doc.set(data, "pid", doc.integer(process.pid));
    count(data, "sessions", registry.sessions());
    count(data, "memory_budget", registry.options().memory_budget);
    if (const auto memory = process_memory()) {
        count(data, "anon_rss", memory->anon_rss);
        count(data, "mapped_rss", memory->mapped_rss);
    }
    const auto workspaces = doc.array();
    for (const auto& host : registry.hosts()) {
        const HostStatus s = host->status();
        const auto item = doc.object();
        doc.set(item, "root", doc.string(s.root));
        doc.set(item, "state", doc.string(to_string(s.state)));
        doc.set(item, "cache_role", doc.string(to_string(s.role)));
        doc.set(item, "cache_dir", doc.string(s.cache_dir));
        count(item, "files_done", s.files_done);
        count(item, "files_pending", s.files_pending);
        doc.set(item, "complete", doc.boolean(s.complete));
        count(item, "memory_bytes", s.memory_bytes);
        count(item, "sessions", s.sessions);
        doc.set(item, "last_used_s", seconds(s.last_used));
        count(item, "epoch", s.epoch);
        count(item, "reloads", s.reloads);
        doc.set(item, "problem", doc.string(s.problem));
        const auto watch = doc.object();
        doc.set(watch, "degraded", doc.boolean(s.watch.degraded));
        doc.set(watch, "problem", doc.string(s.watch.reason));
        count(watch, "too_large", s.watch.too_large);
        count(watch, "binary", s.watch.binary);
        count(watch, "symlinks", s.watch.symlinks_skipped);
        count(watch, "unreadable", s.watch.unreadable);
        doc.set(item, "watch", watch);
        if (const auto snap = host->latest()) {
            const auto stats = indexer::index_stats(*snap, snap->languages());
            const auto index = doc.object();
            count(index, "files", stats.files);
            count(index, "symbols", stats.symbols);
            render::set_stats(doc, index, stats);
            render::set_left_out(doc, index, snap->status());
            doc.set(item, "index", index);
        }
        doc.push(workspaces, item);
    }
    doc.set(data, "workspaces", workspaces);
}

} // namespace ulsp::session
