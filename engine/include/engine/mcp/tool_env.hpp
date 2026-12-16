// What one tool answer runs against: a snapshot, the workspace root, the
// size tier, a deadline, and — over MCP — the session's memory (dedup of
// source already sent, focus history for map personalisation). The CLI
// builds the same ToolEnv without a session, so `ulsp explore` and the MCP
// `explore` are one code path.
#ifndef ULSP_ENGINE_MCP_TOOL_ENV_HPP
#define ULSP_ENGINE_MCP_TOOL_ENV_HPP

#include "engine/core/clock.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/render/budget.hpp"

#include <chrono>
#include <filesystem>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::session {
class WorkspaceHost;
} // namespace ulsp::session

namespace ulsp::mcp {

/// Default tool deadline: under dz's 10 s call timeout (dz contract #10).
inline constexpr std::chrono::milliseconds default_deadline{8000};

/// When an answer must be returned, partial or not. Also fires on cancellation.
class Deadline {
public:
    Deadline(const core::Clock& clock, std::chrono::milliseconds budget, std::stop_token stop = {})
        : clock_(&clock), at_(clock.now() + budget), stop_(std::move(stop)) {}

    bool passed() const noexcept { return stop_.stop_requested() || clock_->now() >= at_; }

    const std::stop_token& stop() const noexcept { return stop_; }

private:
    const core::Clock* clock_;
    std::chrono::steady_clock::time_point at_;
    std::stop_token stop_;
};

/// One MCP connection's memory. Tool calls run concurrently on interactive
/// workers, so it locks; every critical section is a set or vector update.
class SessionState {
public:
    /// True when `key` was sent before in this session; records it either way.
    bool seen(const std::string& key);

    /// Paths and handles the session asked about, newest last (bounded).
    void note_focus(const std::vector<std::string>& items);
    std::vector<std::string> focus() const;

private:
    static constexpr std::size_t max_focus = 32;

    mutable std::mutex mutex_;
    std::set<std::string, std::less<>> sent_;
    std::vector<std::string> focus_;
};

struct ToolEnv {
    indexer::SnapshotPtr snap;
    std::filesystem::path root;
    Deadline deadline;
    /// Null outside MCP (the CLI): no dedup, no focus history.
    SessionState* session = nullptr;
    /// The workspace `snap` came from: `settle` and the write tools' audit
    /// line go through it. Null outside MCP (the CLI).
    session::WorkspaceHost* host = nullptr;
    /// The workspace's cache directory: piped-in history lives under it
    /// (index/history.hpp). Empty: no history.
    std::filesystem::path cache_dir;
    /// What the workspace last answered from before this call took in the disk
    /// (`settle` says what changed since). Null: nothing yet, or outside MCP.
    indexer::SnapshotPtr before = nullptr;

    render::BudgetTier tier() const noexcept { return render::tier_for(snap->files().size()); }
};

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_TOOL_ENV_HPP
