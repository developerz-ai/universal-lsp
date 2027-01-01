#include "lsp/folders.hpp"

#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/mcp/tool_env.hpp"

#include <algorithm>
#include <system_error>

namespace ulsp::lsp::detail {

namespace fs = std::filesystem;

indexer::SnapshotPtr Folder::peek() const {
    return host != nullptr ? host->latest() : nullptr;
}

std::string Folder::trouble() const {
    return host != nullptr ? host->status().problem : problem;
}

indexer::SnapshotPtr Folder::snapshot(const std::stop_token& stop) const {
    if (host == nullptr) {
        return nullptr;
    }
    if (host->state() == session::HostState::cold) {
        host->wake(); // the first load runs, or failed and is tried again; no wait for either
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
    return caught_up(prepare);
}

indexer::SnapshotPtr Folder::caught_up(const std::function<session::Answerable()>& prepare) const {
    try {
        return prepare().snapshot;
    } catch (const core::Cancelled&) {
        throw;
    } catch (const core::Error&) {
        return host->latest(); // the host logged it and ulsp/status shows it as the problem
    }
}

std::string Folder::lacks(const indexer::SnapshotPtr& snap) const {
    if (host == nullptr) {
        return problem;
    }
    if (snap == nullptr) {
        const std::string failed = trouble();
        return failed.empty() ? "the index is still being loaded" : failed;
    }
    const indexer::IndexStatus& status = snap->status();
    return status.whole()      ? ""
           : status.reconciled ? core::counted(status.pending, "file") + " not indexed yet"
                               : "the disk is still being read";
}

std::string Folder::lacks() const {
    const auto snap = peek();
    const bool asleep =
        snap == nullptr && host != nullptr && host->state() == session::HostState::evicted;
    return asleep ? "" : lacks(snap);
}

std::string Folder::lacks_after_catching_up(const std::stop_token& stop) const {
    auto snap = snapshot(stop);
    if (snap != nullptr && snap->status().whole() && snap->status().unreadable != nullptr) {
        // No event says that it can be read by now, and what is refused for it would be for ever.
        snap = caught_up([&] { return host->settle(stop, mcp::default_deadline); });
    }
    if (snap != nullptr && !snap->status().whole() &&
        snap->status().pending <= indexer::WorkspaceIndex::bulk_batch) {
        snap = caught_up([&] { return host->prepare({}, stop, mcp::default_deadline); });
    }
    return lacks(snap);
}

FolderPtr Folders::open(const std::string& uri) const {
    auto folder = std::make_shared<Folder>();
    folder->uri = uri;
    const std::optional<fs::path> path = uri_to_path(uri);
    std::error_code ec;
    if (!path || !fs::is_directory(*path, ec)) {
        folder->problem = "workspace folder " + uri + " is not a local directory";
        return folder;
    }
    try {
        folder->root = fs::canonical(*path);
        folder->config = std::make_unique<workspace::FollowedConfig>(folder->root, "");
        folder->lease = workspaces_.acquire(folder->root);
        folder->host = &folder->lease.host();
        if (complete_ != nullptr) {
            folder->host->when_complete(complete_);
        }
        folder->host->load();
    } catch (const std::exception& e) {
        // Its own: the other folders open. Reported by ulsp/status.
        folder->host = nullptr;
        folder->problem = e.what();
    }
    return folder;
}

void Folders::add(const WorkspaceFolder& folder) {
    FolderPtr opened = open(folder.uri);
    const std::scoped_lock lock(mutex_);
    std::erase_if(folders_, [&](const FolderPtr& f) { return f->uri == folder.uri; });
    folders_.push_back(std::move(opened));
}

void Folders::retry_failed() {
    for (const FolderPtr& failed : all()) {
        if (failed->host != nullptr) {
            continue;
        }
        const FolderPtr opened = open(failed->uri);
        const std::scoped_lock lock(mutex_);
        // Not one the client removed, or named again, meanwhile.
        std::ranges::replace(folders_, failed, opened);
    }
}

void Folders::remove(std::string_view uri) {
    // Its lease goes with the last request that uses it: without another one, the
    // workspace is evicted after the grace period.
    const std::scoped_lock lock(mutex_);
    std::erase_if(folders_, [&](const FolderPtr& f) { return f->uri == uri; });
}

std::optional<Folders::Hit> Folders::locate(const fs::path& path) const {
    const std::string target = core::path_to_utf8(path);
    const std::scoped_lock lock(mutex_);
    std::optional<Hit> best;
    std::size_t best_length = 0;
    for (const FolderPtr& folder : folders_) {
        if (!folder->host) {
            continue;
        }
        const std::string root = core::path_to_utf8(folder->root);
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
