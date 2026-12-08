#include "lsp/folders.hpp"

#include "engine/lsp/uri.hpp"

#include <algorithm>
#include <system_error>

namespace ulsp::lsp::detail {

namespace fs = std::filesystem;

indexer::SnapshotPtr Folder::snapshot() const {
    if (!host) {
        return nullptr;
    }
    try {
        return host->snapshot(std::chrono::milliseconds{0});
    } catch (const mcp::IndexUnavailable&) {
        return nullptr; // loading, or unusable: answer from the open documents
    }
}

void Folders::add(const WorkspaceFolder& folder) {
    auto entry = std::make_shared<Folder>();
    entry->uri = folder.uri;
    const std::optional<fs::path> path = uri_to_path(folder.uri);
    std::error_code ec;
    if (!path || !fs::is_directory(*path, ec)) {
        entry->problem = "workspace folder " + folder.uri + " is not a local directory";
    } else {
        entry->root = fs::canonical(*path);
        mcp::IndexHostOptions options = template_;
        options.root = entry->root;
        try {
            entry->host = std::make_unique<mcp::IndexHost>(std::move(options));
        } catch (const core::ConfigError& e) {
            entry->problem = e.what(); // an unusable cache directory: reported by ulsp/status
        }
    }
    const std::scoped_lock lock(mutex_);
    std::erase_if(folders_, [&](const FolderPtr& f) { return f->uri == folder.uri; });
    folders_.push_back(std::move(entry));
}

void Folders::remove(std::string_view uri) {
    std::vector<FolderPtr> removed;
    {
        const std::scoped_lock lock(mutex_);
        for (auto it = folders_.begin(); it != folders_.end();) {
            if ((*it)->uri == uri) {
                removed.push_back(std::move(*it));
                it = folders_.erase(it);
            } else {
                ++it;
            }
        }
    }
    // `removed` stops its hosts here, outside the lock (a host joins its owner).
}

std::optional<Folders::Hit> Folders::locate(const fs::path& path) const {
    const std::string target = path.generic_string();
    const std::scoped_lock lock(mutex_);
    std::optional<Hit> best;
    std::size_t best_length = 0;
    for (const FolderPtr& folder : folders_) {
        if (!folder->host) {
            continue;
        }
        const std::string root = folder->root.generic_string();
        const bool inside = target.size() > root.size() && target.starts_with(root) &&
                            (root.ends_with('/') || target[root.size()] == '/');
        if (inside && root.size() >= best_length) {
            best_length = root.size();
            const std::size_t skip = root.size() + (root.ends_with('/') ? 0 : 1);
            best = Hit{folder, target.substr(skip)};
        }
    }
    return best;
}

std::vector<FolderPtr> Folders::all() const {
    const std::scoped_lock lock(mutex_);
    return folders_;
}

} // namespace ulsp::lsp::detail
