// A watcher for tests that write to a workspace whose host is loaded, or loads meanwhile on
// its own thread. What they write lands before the walk of that load or after it; with a
// watcher that never reports (watch::NullWatcher) the second is never indexed, and `settle`
// answers without it: it reads what the watcher reports, not the disk.
#ifndef ULSP_TESTS_ENGINE_WORKSPACE_RESCAN_WATCHER_HPP
#define ULSP_TESTS_ENGINE_WORKSPACE_RESCAN_WATCHER_HPP

#include "engine/watch/watcher.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::test {

/// Reports the whole tree as changed on the first poll after `looks` was raised, and nothing
/// otherwise: raise it after a write and before the `settle` that has to see it.
class RescanWatcher final : public watch::Watcher {
public:
    explicit RescanWatcher(const std::atomic<std::uint64_t>& looks)
        : looks_(looks), seen_(looks.load()) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        if (const auto looks = looks_.load(); looks != seen_) {
            seen_ = looks;
            out.push_back({watch::WatchEvent::Kind::subtree, {}});
        }
    }

private:
    const std::atomic<std::uint64_t>& looks_;
    std::uint64_t seen_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_WORKSPACE_RESCAN_WATCHER_HPP
