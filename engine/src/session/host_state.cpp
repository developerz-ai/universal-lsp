// The half of WorkspaceHost any thread may call: what it reports (state, role,
// use, sessions, the published snapshot) and its audit log. The host thread and
// the work it does are workspace_host.cpp.
#include "engine/session/workspace_host.hpp"

namespace ulsp::session {
namespace {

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

HostStatus WorkspaceHost::status() const {
    const std::scoped_lock lock(status_mutex_);
    HostStatus out = status_;
    out.state = state_.load();
    out.sessions = sessions_.load();
    out.memory_bytes = memory_.load();
    out.last_used = last_used();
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
