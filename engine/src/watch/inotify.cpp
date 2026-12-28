// Linux: one inotify watch per non-ignored directory. inotify is not
// recursive, so a directory created (or moved in) is reported as a `subtree`
// event: the workspace walks it, which both finds files written before its
// watch existed and adds watches for everything below.
//
// `.git/` is ignored, so the workspace never asks for a watch there. This
// backend takes two of its own (watch/vcs_state.hpp): a checkout, rebase or
// pull is then one rescan of the root, and an edited `info/exclude` is seen.
#include "watch/inotify.hpp"

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/watch/vcs_state.hpp"
#include "engine/watch/watcher.hpp"

#include <poll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <utility>

namespace ulsp::watch {
namespace {

constexpr std::uint32_t watch_mask = IN_CREATE | IN_DELETE | IN_MODIFY | IN_CLOSE_WRITE |
                                     IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF |
                                     IN_ONLYDIR | IN_DONT_FOLLOW | IN_EXCL_UNLINK;

class InotifyWatcher final : public Watcher {
public:
    InotifyWatcher(std::filesystem::path root, LookAtRoot look)
        : root_(std::move(root)), look_(std::move(look)),
          fd_(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
        if (!fd_.valid()) {
            throw core::IoError("watch::inotify",
                                std::string("inotify_init1 failed: ") + std::strerror(errno),
                                "raise fs.inotify.max_user_instances, or close other watchers");
        }
        watch_vcs_state();
    }

    AddResult add_directory(std::string_view dir) override {
        const std::filesystem::path full = dir.empty() ? root_ : root_ / dir;
        // Before the watch: one that is replaced in between is another one at the next poll. One
        // that comes in between is not watched yet: nothing could tell it from the next.
        const auto here = dir.empty() ? look_(root_) : RootPlace{};
        if (dir.empty() && !here.id) {
            miss_root();
            return AddResult::ok;
        }
        const int wd = ::inotify_add_watch(fd_.get(), full.c_str(), watch_mask);
        if (wd < 0) {
            if (errno == ENOSPC || errno == ENOMEM) {
                return AddResult::limit_reached; // fs.inotify.max_user_watches, or no memory
            }
            if (dir.empty()) {
                miss_root();
            }
            return AddResult::ok; // vanished or not a directory: its parent reports that
        }
        // The same inode re-added (a moved directory) updates its path.
        dirs_.insert_or_assign(wd, std::string(dir));
        if (dir.empty()) {
            watched_ = here.id;
            if (std::exchange(root_gone_, false)) {
                watch_vcs_state(); // another tree has another `.git`
            }
        }
        return AddResult::ok;
    }

    void poll(std::chrono::milliseconds timeout, std::vector<WatchEvent>& out) override {
        if (root_gone_) {
            if (root_is_back()) {
                look_at_all(out); // no event says what is in it
                return;
            }
        } else if (is_replaced()) {
            lose_root(out);
            static_cast<void>(root_is_back()); // another tree may be there already
            return;                            // what is queued is of the one that went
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
        const bool was_gone = root_gone_;
        drain(out);
        if (root_gone_ && !was_gone) {
            static_cast<void>(root_is_back()); // as above: all of it is looked at already
        }
    }

private:
    /// Absent (not a repository, or `.git` is a worktree's file): no watch, and the per-file
    /// events still carry every change.
    void watch_vcs_state() {
        for (const std::string_view dir : vcs_state_dirs) {
            static_cast<void>(InotifyWatcher::add_directory(dir));
        }
    }

    /// The root was to be watched and is not, and it has no parent here that reports it: each poll
    /// looks for it. One that was watched before is compared there.
    void miss_root() { root_gone_ = root_gone_ || !watched_; }

    /// Whether the directory that is watched is no longer the one at the path. The kernel says that
    /// one was deleted when nobody is in it any more, and `ulsp serve --mcp` is started in it, as
    /// is the shell beside it. Where nobody was in it the event says it: the next directory often
    /// has the same number then.
    bool is_replaced() const {
        if (!watched_) {
            return false;
        }
        const RootPlace now = look_(root_);
        return now.empty || (now.id && now.id != watched_);
    }

    static void look_at_all(std::vector<WatchEvent>& out) {
        out.push_back({WatchEvent::Kind::subtree, {}});
    }

    /// The root was deleted, or moved and took its watches along: nothing that is watched is of
    /// the workspace any more. A worktree that is removed and added again is daily work, so its
    /// place is looked at from now on, at each poll.
    void lose_root(std::vector<WatchEvent>& out) {
        for (const int wd : dirs_ | std::views::keys) {
            static_cast<void>(::inotify_rm_watch(fd_.get(), wd)); // most are gone with their dirs
        }
        dirs_.clear();
        watched_.reset();
        root_gone_ = true;
        look_at_all(out);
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
    LookAtRoot look_;
    core::UniqueFd fd_;
    std::unordered_map<int, std::string> dirs_; // wd → workspace-relative dir, trailing '/'
    std::optional<RootId> watched_;             // the root, while it is watched
    bool root_gone_ = false;                    // it is to be watched, and is not
};

} // namespace

RootPlace look_at_root(const std::filesystem::path& root) {
    struct stat info {};

    if (::lstat(root.c_str(), &info) != 0) {
        return {std::nullopt, errno == ENOENT || errno == ENOTDIR};
    }
    return S_ISDIR(info.st_mode) ? RootPlace{RootId{info.st_dev, info.st_ino}, false}
                                 : RootPlace{std::nullopt, true};
}

std::unique_ptr<Watcher> make_inotify_watcher(const std::filesystem::path& root, LookAtRoot look) {
    return std::make_unique<InotifyWatcher>(root, std::move(look));
}

std::unique_ptr<Watcher> make_native_watcher(const std::filesystem::path& root) {
    return make_inotify_watcher(root, look_at_root);
}

} // namespace ulsp::watch
