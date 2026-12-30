// The half of WorkspaceHost any thread may call: what it reports (state, role,
// use, sessions, the published snapshot) and its audit log. The host thread and
// the work it does are workspace_host.cpp.
#include "engine/index/read_places.hpp"
#include "engine/session/workspace_host.hpp"

#include <atomic>
#include <filesystem>
#include <system_error>

namespace ulsp::session {
namespace {

/// Set once LanguageRegistry::builtin() has returned in this process.
std::atomic<bool> builtin_languages_built{false};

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

void drop_queries(const HostOptions& options) noexcept {
    if (options.registry != nullptr) {
        options.registry->drop_queries();
    } else if (builtin_languages_built.load()) {
        analysis::parse::LanguageRegistry::builtin().drop_queries(); // built: cannot throw
    }
}

std::shared_ptr<const analysis::parse::LanguageRegistry> WorkspaceHost::languages() {
    return languages_.current();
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

std::uint64_t WorkspaceHost::memory_bytes() const {
    const auto snap = latest();
    return memory_.load() + (snap ? snap->read_places().bytes() : 0);
}

HostStatus WorkspaceHost::status() const {
    const std::uint64_t memory = memory_bytes(); // it locks too
    std::error_code ec;
    const bool is_there = std::filesystem::is_directory(root_, ec); // a dead mount takes its time
    if (is_there) {
        static_cast<void>(std::filesystem::directory_iterator(root_, ec));
    }
    const bool is_shut = ec == std::errc::permission_denied; // it, or one above it
    const std::scoped_lock lock(status_mutex_);
    HostStatus out = status_;
    out.state = state_.load();
    out.sessions = sessions_.load();
    out.memory_bytes = memory;
    out.last_used = last_used();
    if (is_shut) { // whatever else is wrong, loading it included, comes of that
        out.problem = "this user may not read the directory, so nothing in it is found "
                      "(fix: run ulsp, or its container, as a user who may)";
    } else if (out.problem.empty() && !is_there) {
        out.problem = "the directory is not there: it was deleted or moved "
                      "(fix: pass where it is now as projectPath)";
    }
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
