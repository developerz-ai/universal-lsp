// macOS: one recursive FSEvents stream on the root, delivered on a private
// serial dispatch queue and handed to `poll` through a locked vector — the
// one place the kernel's thread meets ours, hence the mutex.
// Compiled only on __APPLE__ (engine/CMakeLists.txt); the guard leaves an empty
// unit for CI's clang-tidy, which lists every tracked source on Linux.
#if defined(__APPLE__)
#include "engine/core/error.hpp"
#include "engine/watch/vcs_state.hpp"
#include "engine/watch/watcher.hpp"

#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>

#include <condition_variable>
#include <mutex>
#include <system_error>
#include <utility>

namespace ulsp::watch {
namespace {

/// Seconds FSEvents may batch before delivering; `flush` cuts it short.
constexpr CFAbsoluteTime latency_s = 0.05;

constexpr FSEventStreamEventFlags lost_events = kFSEventStreamEventFlagMustScanSubDirs |
                                                kFSEventStreamEventFlagUserDropped |
                                                kFSEventStreamEventFlagKernelDropped;

constexpr FSEventStreamEventFlags dir_shape_change = kFSEventStreamEventFlagItemCreated |
                                                     kFSEventStreamEventFlagItemRemoved |
                                                     kFSEventStreamEventFlagItemRenamed;

class FsEventsWatcher final : public Watcher {
public:
    explicit FsEventsWatcher(const std::filesystem::path& root) {
        std::error_code ec;
        root_ = std::filesystem::canonical(root, ec).string(); // events carry canonical paths
        if (ec) {
            throw core::IoError("watch::fsevents",
                                "cannot resolve '" + root.string() + "': " + ec.message(),
                                "check the workspace root exists");
        }
        CFStringRef path = CFStringCreateWithFileSystemRepresentation(nullptr, root_.c_str());
        CFArrayRef paths = CFArrayCreate(nullptr, reinterpret_cast<const void**>(&path), 1,
                                         &kCFTypeArrayCallBacks);
        FSEventStreamContext context{0, this, nullptr, nullptr, nullptr};
        stream_ = FSEventStreamCreate(nullptr, &FsEventsWatcher::callback, &context, paths,
                                      kFSEventStreamEventIdSinceNow, latency_s,
                                      kFSEventStreamCreateFlagFileEvents |
                                          kFSEventStreamCreateFlagNoDefer |
                                          kFSEventStreamCreateFlagWatchRoot);
        CFRelease(paths);
        CFRelease(path);
        if (stream_ == nullptr) {
            throw core::IoError("watch::fsevents", "FSEventStreamCreate failed for '" + root_ + "'",
                                "check the workspace root is a readable directory");
        }
        queue_ = dispatch_queue_create("ulsp.watch.fsevents", DISPATCH_QUEUE_SERIAL);
        FSEventStreamSetDispatchQueue(stream_, queue_);
        if (!FSEventStreamStart(stream_)) {
            release();
            throw core::IoError("watch::fsevents", "FSEventStreamStart failed for '" + root_ + "'",
                                "check the workspace root is a readable directory");
        }
    }

    ~FsEventsWatcher() override { release(); }

    AddResult add_directory(std::string_view /*dir*/) override { return AddResult::ok; }

    void poll(std::chrono::milliseconds timeout, std::vector<WatchEvent>& out) override {
        std::unique_lock lock(mutex_);
        arrived_.wait_for(lock, timeout, [this] { return !pending_.empty(); });
        for (WatchEvent& event : pending_) {
            out.push_back(std::move(event));
        }
        pending_.clear();
    }

    void flush() override { FSEventStreamFlushSync(stream_); }

private:
    static void callback(ConstFSEventStreamRef /*stream*/, void* info, size_t count, void* paths,
                         const FSEventStreamEventFlags flags[],
                         const FSEventStreamEventId /*ids*/[]) {
        auto* self = static_cast<FsEventsWatcher*>(info);
        auto* const* names = static_cast<char* const*>(paths);
        const std::scoped_lock lock(self->mutex_);
        for (size_t i = 0; i < count; ++i) {
            self->translate(names[i], flags[i]);
        }
        self->arrived_.notify_all();
    }

    void translate(std::string_view absolute, FSEventStreamEventFlags flags) {
        if ((flags & kFSEventStreamEventFlagRootChanged) != 0 || !absolute.starts_with(root_)) {
            pending_.push_back({WatchEvent::Kind::overflow, {}});
            return;
        }
        std::string rel(absolute.substr(root_.size()));
        while (rel.starts_with('/')) {
            rel.erase(0, 1);
        }
        const bool is_dir = (flags & kFSEventStreamEventFlagItemIsDir) != 0;
        if ((flags & lost_events) != 0) {
            pending_.push_back(rel.empty()
                                   ? WatchEvent{WatchEvent::Kind::overflow, {}}
                                   : WatchEvent{WatchEvent::Kind::subtree, rel + "/", true});
            return;
        }
        if (rel.empty()) {
            return; // the root's own metadata
        }
        if (in_vcs_dir(rel)) {
            if (!is_dir && vcs_rewrites_tree(rel)) {
                pending_.push_back({WatchEvent::Kind::subtree, {}});
            }
            return;
        }
        if (is_dir) {
            if ((flags & dir_shape_change) != 0) {
                pending_.push_back({WatchEvent::Kind::subtree, rel + "/"});
            }
            return;
        }
        pending_.push_back({WatchEvent::Kind::path, std::move(rel)});
    }

    void release() noexcept {
        if (stream_ != nullptr) {
            FSEventStreamStop(stream_);
            FSEventStreamInvalidate(stream_);
            FSEventStreamRelease(stream_);
            stream_ = nullptr;
        }
        if (queue_ != nullptr) {
            // Drain callbacks already queued: they hold `this`.
            dispatch_sync_f(queue_, nullptr, [](void*) {});
            dispatch_release(queue_);
            queue_ = nullptr;
        }
    }

    std::string root_;
    FSEventStreamRef stream_ = nullptr;
    dispatch_queue_t queue_ = nullptr;
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<WatchEvent> pending_;
};

} // namespace

std::unique_ptr<Watcher> make_native_watcher(const std::filesystem::path& root) {
    return std::make_unique<FsEventsWatcher>(root);
}

} // namespace ulsp::watch

#endif // defined(__APPLE__)
