// One client connection's view of the process (plan 101 slice 16): which
// workspaces it has named so far, leased for as long as it stays connected,
// and the one a request that names none is about: the one the client's
// directory belongs to (cache/workspace_root.hpp). Workspaces are created
// lazily by the first request naming them (ADR 0015).
#ifndef ULSP_ENGINE_SESSION_SESSION_HPP
#define ULSP_ENGINE_SESSION_SESSION_HPP

#include "engine/cache/workspace_root.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/once.hpp"
#include "engine/rpc/json.hpp"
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
    /// `cwd`: the client's directory.
    Session(WorkspaceRegistry& registry, std::filesystem::path cwd, const ProcessInfo& process);
    ~Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    /// The workspace `project_path` names, absolute or relative to the client's
    /// directory, as it is; empty: the one that directory belongs to. Leased to this
    /// session. Throws ConfigError when it is not a directory.
    WorkspaceHost& workspace(std::string_view project_path);

    /// What `project_path` says before the filesystem is asked: absolute, or joined to
    /// the client's directory; that directory when empty. Takes no lock: the I/O thread
    /// calls it.
    std::filesystem::path named_root(std::string_view project_path) const;

    /// The workspace the client's directory belongs to. Reads the disk, once: never on
    /// the I/O thread.
    const cache::WorkspaceRoot& own_root();

    /// Whether this session's answers are of the workspace at `root`, as WorkspaceHost::root() has
    /// it: the one the client's directory belongs to, or one that a call of it has named. Loads
    /// none. Never on the I/O thread, as own_root().
    bool asks(const std::filesystem::path& root);

    const std::filesystem::path& cwd() const noexcept { return cwd_; }

    WorkspaceRegistry& registry() const noexcept { return registry_; }

    const ProcessInfo& process() const noexcept { return process_; }

private:
    WorkspaceRegistry& registry_;
    const ProcessInfo& process_;
    const std::filesystem::path cwd_;
    core::Once own_root_found_;
    cache::WorkspaceRoot own_root_;
    /// Guards `leases_` only: never held over the disk.
    std::mutex mutex_;
    std::map<std::filesystem::path, Lease> leases_;
};

/// The `status` text: the process, then one block per workspace it hosts —
/// with its index (epoch, symbols, edges, files per language) when loaded.
/// Starts `status: ok` and carries `uptime:` (both pinned by the smoke test).
/// `only`: that workspace's block alone, the process as ever.
std::string render_status(const WorkspaceRegistry& registry, const ProcessInfo& process,
                          const WorkspaceHost* only = nullptr);

/// The same for a client: the blocks of the workspaces that it asks (Session::asks), and one line
/// for each other, with what is wrong with it. A daemon serves those of everybody.
std::string render_status(Session& session);

/// The same as JSON, into the object `data` (`ulsp daemon status --json`).
void set_status(const WorkspaceRegistry& registry, const ProcessInfo& process, rpc::MutDoc& doc,
                rpc::MutVal data);

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_SESSION_HPP
