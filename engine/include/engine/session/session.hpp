// One client connection's view of the process (plan 101 slice 16): which
// workspaces it has named so far, leased for as long as it stays connected,
// and the default root a request falls back to (MCP: the client's cwd; LSP:
// the first workspace folder). Workspaces are created lazily by the first
// request naming them (ADR 0015).
#ifndef ULSP_ENGINE_SESSION_SESSION_HPP
#define ULSP_ENGINE_SESSION_SESSION_HPP

#include "engine/core/clock.hpp"
#include "engine/session/workspace_registry.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::session {

/// What `status` says about the process itself.
struct ProcessInfo {
    /// "daemon" or "runner".
    std::string mode;
    std::int64_t pid = 0;
    std::chrono::steady_clock::time_point started;
    const core::Clock* clock = nullptr;
};

class Session {
public:
    Session(WorkspaceRegistry& registry, std::filesystem::path default_root,
            const ProcessInfo& process);
    ~Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    /// The workspace `project_path` names — absolute, or relative to the
    /// default root; empty means the default root — leased to this session.
    /// Throws ConfigError when it is not a directory.
    WorkspaceHost& workspace(std::string_view project_path);

    /// The root `project_path` names, as `workspace` resolves it before it
    /// asks the filesystem: absolute, or joined to the default root.
    std::filesystem::path named_root(std::string_view project_path) const;

    /// Replaces the default root (LSP: the first workspace folder).
    void set_default_root(std::filesystem::path root);

    std::filesystem::path default_root() const;

    WorkspaceRegistry& registry() const noexcept { return registry_; }

    const ProcessInfo& process() const noexcept { return process_; }

private:
    WorkspaceRegistry& registry_;
    const ProcessInfo& process_;
    mutable std::mutex mutex_;
    std::filesystem::path default_root_;
    std::map<std::filesystem::path, Lease> leases_;
};

/// The `status` text: the process, then one block per workspace it hosts —
/// with its index (epoch, symbols, edges, files per language) when loaded.
/// Starts `status: ok` and carries `uptime_s:` (both pinned by the smoke test).
std::string render_status(const WorkspaceRegistry& registry, const ProcessInfo& process);

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_SESSION_HPP
