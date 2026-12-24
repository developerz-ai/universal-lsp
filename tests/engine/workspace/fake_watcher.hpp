// A watcher the test drives: events are queued by hand, watched directories
// recorded, and a watch limit can be imposed. Fake the outside (the kernel),
// run the inside (debounce, stat, hash, table, epochs) for real.
#ifndef ULSP_TESTS_ENGINE_WORKSPACE_FAKE_WATCHER_HPP
#define ULSP_TESTS_ENGINE_WORKSPACE_FAKE_WATCHER_HPP

#include "engine/watch/watcher.hpp"

#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

/// Owned by the test; the watcher (owned by the workspace) refers to it.
struct FakeKernel {
    std::vector<watch::WatchEvent> queued;
    std::vector<std::string> watched;
    /// Every directory a watch was asked for, each time: the walk lists it next.
    std::vector<std::string> listed;
    /// Of different directories: one that is watched already takes no other watch.
    std::size_t watch_limit = std::numeric_limits<std::size_t>::max();
    std::size_t flushes = 0;
    /// Runs as a directory's watch starts: what another process does in that instant.
    std::function<void(std::string_view dir)> on_watch;

    void path(std::string p) { queued.push_back({watch::WatchEvent::Kind::path, std::move(p)}); }

    void subtree(std::string p) {
        queued.push_back({watch::WatchEvent::Kind::subtree, std::move(p)});
    }

    /// FSEvents' MustScanSubDirs for a directory below the root.
    void lost_subtree(std::string p) {
        queued.push_back({watch::WatchEvent::Kind::subtree, std::move(p), true});
    }

    void overflow() { queued.push_back({watch::WatchEvent::Kind::overflow, {}}); }
};

class FakeWatcher final : public watch::Watcher {
public:
    explicit FakeWatcher(FakeKernel& kernel) : kernel_(kernel) {}

    watch::AddResult add_directory(std::string_view dir) override {
        kernel_.listed.emplace_back(dir);
        const std::set<std::string_view> held(kernel_.watched.begin(), kernel_.watched.end());
        if (held.size() >= kernel_.watch_limit && !held.contains(dir)) {
            return watch::AddResult::limit_reached;
        }
        kernel_.watched.emplace_back(dir);
        if (kernel_.on_watch) {
            kernel_.on_watch(dir);
        }
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        for (auto& event : kernel_.queued) {
            out.push_back(std::move(event));
        }
        kernel_.queued.clear();
    }

    void flush() override { ++kernel_.flushes; }

private:
    FakeKernel& kernel_;
};

inline std::unique_ptr<watch::Watcher> fake_watcher(FakeKernel& kernel) {
    return std::make_unique<FakeWatcher>(kernel);
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_WORKSPACE_FAKE_WATCHER_HPP
