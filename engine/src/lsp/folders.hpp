// The session's workspace folders (multi-root from day one, spec §11), each
// with its own index host: the index is opened from the cache — or built,
// when nobody ran `ulsp init` — on the host's owner thread, kept fresh by the
// host's watcher (out-of-editor writes are the default case), and read here
// only through published snapshots, never waited for: a request answers from
// the open documents alone while a folder's index is still loading.
#ifndef ULSP_ENGINE_SRC_LSP_FOLDERS_HPP
#define ULSP_ENGINE_SRC_LSP_FOLDERS_HPP

#include "engine/lsp/server.hpp"
#include "engine/mcp/index_host.hpp"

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
    /// Null when the folder could not be opened; `problem` says why.
    std::unique_ptr<mcp::IndexHost> host;
    std::string problem;

    /// The newest published snapshot; null while loading or unavailable.
    /// Never waits.
    indexer::SnapshotPtr snapshot() const;
};

using FolderPtr = std::shared_ptr<const Folder>;

class Folders {
public:
    /// `host` is the template every folder's IndexHostOptions starts from.
    explicit Folders(mcp::IndexHostOptions host) : template_(std::move(host)) {}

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
    mcp::IndexHostOptions template_;
    mutable std::mutex mutex_;
    std::vector<FolderPtr> folders_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_FOLDERS_HPP
