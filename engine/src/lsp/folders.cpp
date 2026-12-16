#include "lsp/folders.hpp"

#include "engine/lsp/uri.hpp"
#include "engine/mcp/tool_env.hpp"

#include <algorithm>
#include <system_error>

namespace ulsp::lsp::detail {

namespace fs = std::filesystem;

indexer::SnapshotPtr Folder::peek() const {
    return host != nullptr ? host->latest() : nullptr;
}

indexer::SnapshotPtr Folder::snapshot(const std::stop_token& stop) const {
    if (host == nullptr) {
        return nullptr;
    }
    host->touch();
    return published_or([&] { return host->prepare({}, stop, mcp::default_deadline); });
}

indexer::SnapshotPtr Folder::snapshot_unasked(const std::stop_token& stop) const {
    if (host == nullptr) {
        return nullptr;
    }
    return published_or([&] { return host->prepare_if_loaded({}, stop, mcp::default_deadline); });
}

indexer::SnapshotPtr
Folder::published_or(const std::function<session::Answerable()>& prepare) const {
    const session::HostState state = host->state();
    if (state == session::HostState::cold) {
        return nullptr; // the first load
    }
    if (state == session::HostState::indexing) {
        if (auto published = host->latest()) {
            return published; // what is indexed so far, rather than waiting for a chunk
        }
    }
    try {
        return prepare().snapshot;
    } catch (const core::Cancelled&) {
        throw;
    } catch (const core::Error&) {
        return host->latest(); // the host logged it and ulsp/status shows it as the problem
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
        try {
            entry->config = workspace::Config::load(entry->root, "");
            entry->host = &workspaces_.workspace(entry->root.string());
            entry->host->load();
        } catch (const core::ConfigError& e) {
            entry->problem = e.what(); // reported by ulsp/status
        }
    }
    const std::scoped_lock lock(mutex_);
    std::erase_if(folders_, [&](const FolderPtr& f) { return f->uri == folder.uri; });
    folders_.push_back(std::move(entry));
}

void Folders::remove(std::string_view uri) {
    // The session keeps its lease on the host: another client may share it,
    // and an unused one is evicted after the grace period.
    const std::scoped_lock lock(mutex_);
    std::erase_if(folders_, [&](const FolderPtr& f) { return f->uri == uri; });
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
