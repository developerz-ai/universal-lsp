// The session's workspace folders (multi-root from day one, spec §11), each
// leased from the connection's session (ADR 0015): the same WorkspaceHost the
// MCP tools and every other session naming that root use. Adding a folder
// starts its load — from the cache, or indexed in the background when nobody
// ran `ulsp init` — kept fresh by the host's watcher (out-of-editor writes are
// the default case), and read here only through published snapshots, never
// waited for: a request answers from the open documents alone while a
// folder's index is still loading.
#ifndef ULSP_ENGINE_SRC_LSP_FOLDERS_HPP
#define ULSP_ENGINE_SRC_LSP_FOLDERS_HPP

#include "engine/lsp/server.hpp"
#include "engine/session/session.hpp"
#include "engine/workspace/config.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

struct Folder {
    std::string uri;
    std::filesystem::path root; // canonical
    /// Null when the folder could not be opened; `problem` says why. Leased
    /// by the session, which outlives the backend.
    session::WorkspaceHost* host = nullptr;
    std::string problem;
    /// As of when the folder was added, like the index's own.
    workspace::Config config;

    /// The newest published snapshot; null while loading or unavailable.
    /// Never waits.
    indexer::SnapshotPtr snapshot() const;
};

using FolderPtr = std::shared_ptr<const Folder>;

class Folders {
public:
    explicit Folders(session::Session& workspaces) : workspaces_(workspaces) {}

    void add(const WorkspaceFolder& folder);
    void remove(std::string_view uri);

    struct Hit {
        FolderPtr folder;
        std::string relative; // '/'-separated, as the index spells paths
    };

    /// The innermost folder containing `path` (canonical).
    std::optional<Hit> locate(const std::filesystem::path& path) const;

    std::vector<FolderPtr> all() const;

private:
    session::Session& workspaces_;
    mutable std::mutex mutex_;
    std::vector<FolderPtr> folders_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_FOLDERS_HPP
