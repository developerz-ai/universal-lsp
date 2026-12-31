// The session's workspace folders (multi-root from day one, spec §11), each
// leased from the process's registry (ADR 0015): the same WorkspaceHost the
// MCP tools and every other session naming that root use. Adding a folder
// starts its load — from the cache, or indexed in the background when nobody
// ran `ulsp init` — kept fresh by the host's watcher (out-of-editor writes are
// the default case), and read here through published snapshots. The first
// load is never waited for: a request answers from the open documents alone
// meanwhile. A folder evicted later (idle, or over the memory budget) reloads
// from its cache for the next request, which waits for it. One that failed to open or
// to load is tried again by the next request: what was wrong may be fixed.
#ifndef ULSP_ENGINE_SRC_LSP_FOLDERS_HPP
#define ULSP_ENGINE_SRC_LSP_FOLDERS_HPP

#include "engine/lsp/server.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/workspace/followed_config.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

struct Folder {
    std::string uri;
    std::filesystem::path root; // canonical
    /// Null when the folder could not be opened; `problem` says why.
    session::WorkspaceHost* host = nullptr;
    /// What keeps `host`: until the folder is removed and no request uses it any more.
    session::Lease lease;
    std::string problem;
    /// As they are on disk, like the index's own. Null while `host` is.
    std::unique_ptr<workspace::FollowedConfig> config;

    /// What a request answers from: the index caught up with the disk, an evicted
    /// workspace reloaded first; while it is still indexing, the newest published
    /// snapshot. Null while the first load runs, when the
    /// folder is unavailable, or when a reload outlasts the answer deadline.
    /// Counts as a use of the workspace. Throws Cancelled when `stop` fires.
    indexer::SnapshotPtr snapshot(const std::stop_token& stop) const;

    /// What the server reads of its own accord (diagnostics): as `snapshot`, but
    /// no use and no reload. It waits for a reload an edit has started.
    indexer::SnapshotPtr snapshot_unasked(const std::stop_token& stop) const;

    /// The newest published snapshot as it is: no use, no reload, no wait.
    indexer::SnapshotPtr peek() const;

    /// What is wrong with the workspace or its `ulsp.toml` now; "" when nothing is.
    std::string trouble() const;

    /// What the index is short of, for the answer that was just given from it; "" when it has
    /// every file, or was not asked because it is evicted.
    std::string lacks() const;

    /// The same for an answer that is about to be read as complete: a few files that changed
    /// are taken in first, and what could not be read is looked at again. It never waits for a
    /// whole index.
    std::string lacks_after_catching_up(const std::stop_token& stop) const;

private:
    std::string lacks(const indexer::SnapshotPtr& snap) const;
    /// What `prepare` gives, or the published snapshot while that would wait for indexing.
    indexer::SnapshotPtr published_or(const std::function<session::Answerable()>& prepare) const;
    /// What `prepare` gives, or the published snapshot when it fails.
    indexer::SnapshotPtr caught_up(const std::function<session::Answerable()>& prepare) const;
};

using FolderPtr = std::shared_ptr<const Folder>;

class Folders {
public:
    explicit Folders(session::WorkspaceRegistry& workspaces) : workspaces_(workspaces) {}

    /// Called on a host's thread whenever a folder's index has become complete. Set
    /// before the first `add`.
    void when_complete(session::WorkspaceHost::Listener then) {
        complete_ = std::make_shared<const session::WorkspaceHost::Listener>(std::move(then));
    }

    void add(const WorkspaceFolder& folder);
    void remove(std::string_view uri);

    /// Opens again the folders that could not be opened.
    void retry_failed();

    struct Hit {
        FolderPtr folder;
        std::string relative; // '/'-separated, as the index spells paths
    };

    /// The innermost folder containing `path` (canonical).
    std::optional<Hit> locate(const std::filesystem::path& path) const;

    std::vector<FolderPtr> all() const;

private:
    FolderPtr open(const std::string& uri) const;

    session::WorkspaceRegistry& workspaces_;
    std::shared_ptr<const session::WorkspaceHost::Listener> complete_;
    mutable std::mutex mutex_;
    std::vector<FolderPtr> folders_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_FOLDERS_HPP
