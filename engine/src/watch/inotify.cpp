// Linux: one inotify watch per non-ignored directory. inotify is not
// recursive, so a directory created (or moved in) is reported as a `subtree`
// event: the workspace walks it, which both finds files written before its
// watch existed and adds watches for everything below.
//
// `.git/` is ignored, so the workspace never asks for a watch there. This
// backend takes two of its own (watch/vcs_state.hpp): a checkout, rebase or
// pull is then one rescan of the root, and an edited `info/exclude` is seen.
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/watch/vcs_state.hpp"
#include "engine/watch/watcher.hpp"

#include <poll.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <ranges>
#include <unordered_map>

namespace ulsp::watch {
namespace {

constexpr std::uint32_t watch_mask = IN_CREATE | IN_DELETE | IN_MODIFY | IN_CLOSE_WRITE |
                                     IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF |
                                     IN_ONLYDIR | IN_DONT_FOLLOW | IN_EXCL_UNLINK;

class InotifyWatcher final : public Watcher {
public:
    explicit InotifyWatcher(std::filesystem::path root)
        : root_(std::move(root)), fd_(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
        if (!fd_.valid()) {
            throw core::IoError("watch::inotify",
                                std::string("inotify_init1 failed: ") + std::strerror(errno),
                                "raise fs.inotify.max_user_instances, or close other watchers");
        }
        watch_vcs_state();
    }

    AddResult add_directory(std::string_view dir) override {
        const std::filesystem::path full = dir.empty() ? root_ : root_ / dir;
        const int wd = ::inotify_add_watch(fd_.get(), full.c_str(), watch_mask);
        if (wd < 0) {
            if (errno == ENOSPC || errno == ENOMEM) {
                return AddResult::limit_reached; // fs.inotify.max_user_watches, or no memory
            }
            return AddResult::ok; // vanished or not a directory: its parent reports that
        }
        // The same inode re-added (a moved directory) updates its path.
        dirs_.insert_or_assign(wd, std::string(dir));
        if (dir.empty() && root_gone_) {
            root_gone_ = false;
            watch_vcs_state(); // another tree has another `.git`
        }
        return AddResult::ok;
    }

    void poll(std::chrono::milliseconds timeout, std::vector<WatchEvent>& out) override {
        if (root_gone_ && root_is_back()) {
            out.push_back({WatchEvent::Kind::subtree, {}}); // no event says what is in it
            return;
        }
        pollfd pfd{fd_.get(), POLLIN, 0};
        const int ready = ::poll(&pfd, 1, static_cast<int>(timeout.count()));
        if (ready < 0 && errno != EINTR) {
            throw core::IoError("watch::inotify",
                                std::string("poll failed: ") + std::strerror(errno),
                                "a bug or a closed descriptor; restart the workspace");
        }
        if (ready <= 0) {
            return;
        }
        drain(out);
    }

private:
    /// Absent (not a repository, or `.git` is a worktree's file): no watch, and the per-file
    /// events still carry every change.
    void watch_vcs_state() {
        for (const std::string_view dir : vcs_state_dirs) {
            static_cast<void>(InotifyWatcher::add_directory(dir));
        }
    }

    /// The root was deleted, or moved and took its watches along: nothing that is watched is of
    /// the workspace any more. `rm -rf` and a new clone are daily work, so its place is looked at
    /// from now on, at each poll.
    void lose_root(std::vector<WatchEvent>& out) {
        for (const int wd : dirs_ | std::views::keys) {
            static_cast<void>(::inotify_rm_watch(fd_.get(), wd)); // most are gone with their dirs
        }
        dirs_.clear();
        root_gone_ = true;
        out.push_back({WatchEvent::Kind::subtree, {}});
    }

    /// Whether there is a directory at the place of the root that can be read. It is watched then.
    bool root_is_back() {
        if (add_directory("") == AddResult::limit_reached) {
            root_gone_ = false; // the walk is told so too, and has the workspace look now and then
        }
        return !root_gone_;
    }

    void drain(std::vector<WatchEvent>& out) {
        alignas(inotify_event) char buffer[64 * 1024];
        for (;;) {
            const ssize_t n = ::read(fd_.get(), buffer, sizeof buffer);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN) {
                    return;
                }
                throw core::IoError("watch::inotify",
                                    std::string("read failed: ") + std::strerror(errno),
                                    "a bug or a closed descriptor; restart the workspace");
            }
            for (ssize_t off = 0; off < n;) {
                inotify_event event{};
                std::memcpy(&event, buffer + off, sizeof event);
                const char* name = buffer + off + sizeof event;
                off += static_cast<ssize_t>(sizeof event + event.len);
                translate(event, event.len > 0 ? std::string_view(name) : std::string_view(), out);
            }
        }
    }

    void translate(const inotify_event& event, std::string_view name,
                   std::vector<WatchEvent>& out) {
        if ((event.mask & IN_Q_OVERFLOW) != 0) {
            out.push_back({WatchEvent::Kind::overflow, {}});
            return;
        }
        const auto it = dirs_.find(event.wd);
        if (it == dirs_.end()) {
            return;
        }
        if ((event.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) != 0) {
            if (it->second.empty()) {
                lose_root(out);
            } else if ((event.mask & IN_IGNORED) != 0) {
                dirs_.erase(it); // the directory is gone; the kernel dropped the watch
            }
            return; // a subdirectory: its parent reported the entry change
        }
        std::string path = it->second + std::string(name);
        if ((event.mask & IN_ISDIR) != 0 && is_vcs_state_dir(path)) {
            // `git init` after startup, or `.git/info` created or replaced: the
            // old watch (if any) died with the old directory. Watch again, and
            // rescan — what was written there before this watch is not reported.
            for (const std::string_view dir : vcs_state_dirs) {
                static_cast<void>(add_directory(dir));
            }
            out.push_back({WatchEvent::Kind::subtree, {}});
            return;
        }
        if (in_vcs_dir(path)) {
            if (vcs_rewrites_tree(path)) {
                out.push_back({WatchEvent::Kind::subtree, {}});
            }
            return;
        }
        if ((event.mask & IN_ISDIR) != 0) {
            out.push_back({WatchEvent::Kind::subtree, path + "/"});
            return;
        }
        out.push_back({WatchEvent::Kind::path, std::move(path)});
    }

    std::filesystem::path root_;
    core::UniqueFd fd_;
    std::unordered_map<int, std::string> dirs_; // wd → workspace-relative dir, trailing '/'
    bool root_gone_ = false;
};

} // namespace

std::unique_ptr<Watcher> make_native_watcher(const std::filesystem::path& root) {
    return std::make_unique<InotifyWatcher>(root);
}

} // namespace ulsp::watch
