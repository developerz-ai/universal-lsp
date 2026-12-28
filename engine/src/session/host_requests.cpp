// The half of WorkspaceHost that posts work to the host thread on a client's
// behalf, and the waiting a request does for it. The work itself is
// workspace_host.cpp.
#include "session/host_impl.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>

namespace ulsp::session {
namespace {

using namespace std::chrono_literals;

/// How often a waiting request looks at its stop token.
constexpr auto stop_poll = 20ms;

/// False once `until` has passed. Throws Cancelled when `stop` fired.
bool in_time(const std::stop_token& stop, std::chrono::steady_clock::time_point until) {
    if (stop.stop_requested()) {
        throw core::Cancelled("session::WorkspaceHost", "the request was cancelled",
                              "expected after a client cancel");
    }
    return std::chrono::steady_clock::now() < until;
}

/// False when `until` passes first. Throws Cancelled when `stop` fires.
template <class T>
bool ready(const std::future<T>& done, const std::stop_token& stop,
           std::chrono::steady_clock::time_point until) {
    const auto look = [&] { return std::min(std::chrono::steady_clock::now() + stop_poll, until); };
    while (done.wait_until(look()) != std::future_status::ready) {
        if (!in_time(stop, until)) {
            return false;
        }
    }
    return true;
}

} // namespace

Answerable WorkspaceHost::wait(std::future<indexer::SnapshotPtr> done, const std::stop_token& stop,
                               std::chrono::milliseconds deadline, const Looked& looked) const {
    if (!ready(done, stop, std::chrono::steady_clock::now() + deadline)) {
        return cut_short(looked->load());
    }
    return Answerable{done.get(), false, {}};
}

Answerable WorkspaceHost::cut_short(bool looked) const {
    cut_since_.store(true);
    const std::scoped_lock lock(status_mutex_);
    Answerable answer{latest_, true, backlog_};
    if (latest_ && !looked) { // what it was published with is not about the disk as it is now
        indexer::IndexStatus status = latest_->status();
        status.reconciled = false;
        answer.snapshot = indexer::IndexSnapshot::restatus(*latest_, status);
    }
    return answer;
}

Answerable WorkspaceHost::prepare(const Demand& demand, const std::stop_token& stop,
                                  std::chrono::milliseconds deadline) {
    touch();
    const auto looked = std::make_shared<std::atomic<bool>>(false);
    return wait(post([this, demand, looked](const std::stop_token& host_stop) {
                    auto snapshot = this->demand(demand, host_stop, looked);
                    touch(); // the idle time counts from the end of a request
                    return snapshot;
                }),
                stop, deadline, looked);
}

Answerable WorkspaceHost::prepare_if_loaded(const Demand& demand, const std::stop_token& stop,
                                            std::chrono::milliseconds deadline) {
    const auto looked = std::make_shared<std::atomic<bool>>(false);
    return wait(post([this, demand, looked](const std::stop_token& host_stop) {
                    return loaded_ ? this->demand(demand, host_stop, looked)
                                   : indexer::SnapshotPtr{};
                }),
                stop, deadline, looked);
}

Answerable WorkspaceHost::settle(const std::stop_token& stop, std::chrono::milliseconds deadline) {
    const auto until = std::chrono::steady_clock::now() + deadline;
    const SettleSpan span(settling_);
    const auto looked = std::make_shared<std::atomic<bool>>(false);
    // Waited for here, not on the host thread, which answers others meanwhile.
    // Shared with the step in flight: a caller that gives up ends it after that chunk.
    std::shared_ptr<IndexSlots::Slot> slot;
    for (bool first = true;; first = false) {
        if (!in_time(stop, until)) { // each step may have been a quick one
            return cut_short(looked->load());
        }
        touch();
        auto done = post([this, first, slot, looked](const std::stop_token& /*host_stop*/) {
            SettleStep step = settle_step(first, slot != nullptr, looked);
            touch(); // the idle time counts from the end of a request
            return step;
        });
        if (!ready(done, stop, until)) {
            return cut_short(looked->load());
        }
        const SettleStep step = done.get();
        if (step.snapshot) {
            return Answerable{step.snapshot, false, {}};
        }
        if (step.retry_sources) {
            slot.reset();
            // Retry pacing belongs to the caller, not the workspace owner.
            std::mutex mutex;
            std::unique_lock lock(mutex);
            std::condition_variable_any wait;
            wait.wait_until(lock, stop,
                            std::min(until, std::chrono::steady_clock::now() + stop_poll),
                            [] { return false; });
            continue;
        }
        if (options_.slots->wanted()) {
            slot.reset(); // requests take turns, a chunk each
        }
        if (step.needs_slot && !slot) {
            auto turn = options_.slots->take(stop, until);
            if (!turn) {
                Answerable answer = cut_short(looked->load());
                answer.backlog.doing = "waiting while other workspaces are indexed";
                return answer;
            }
            slot = std::make_shared<IndexSlots::Slot>(std::move(*turn));
        }
    }
}

void WorkspaceHost::load() {
    touch();
    // Fire and forget: ensure_loaded publishes a failure to status() itself.
    static_cast<void>(post([this](const std::stop_token& /*host_stop*/) { ensure_loaded(); }));
}

void WorkspaceHost::wake() {
    touch();
    wakes_.fetch_add(1); // an eviction queued or under way reloads after itself
    // One load anew for a failed one, however many ask before it has run.
    if (load_failed_.exchange(false) || state() == HostState::evicted) {
        load();
    }
}

void WorkspaceHost::integrate_disk() {
    if (!loaded()) {
        return; // no thread for a hint; below, an unload may have come first
    }
    static_cast<void>(post([this](const std::stop_token& host_stop) {
        if (loaded_) { // bulk work is left to the background
            demand({}, host_stop, std::make_shared<std::atomic<bool>>(false));
        }
    }));
}

void WorkspaceHost::set_interactive(const std::string& path, bool interactive) {
    static_cast<void>(post([this, path, interactive](const std::stop_token& /*host_stop*/) {
        if (interactive) {
            interactive_.insert(path);
        } else {
            interactive_.erase(path);
        }
        if (loaded_) {
            loaded_->index->set_interactive(path, interactive);
        }
    }));
}

std::future<void> WorkspaceHost::evict() {
    return post_eviction([](const WorkspaceHost& /*host*/) { return true; });
}

std::future<void>
WorkspaceHost::evict_unless_used_since(std::chrono::steady_clock::time_point seen) {
    return post_eviction([seen](const WorkspaceHost& host) { return host.last_used() <= seen; });
}

std::future<void> WorkspaceHost::post_eviction(std::function<bool(const WorkspaceHost&)> still) {
    return post([this, still = std::move(still),
                 wakes = wakes_.load()](const std::stop_token& /*host_stop*/) {
        if (!still(*this)) {
            return;
        }
        unload();
        // `wake` counts, then looks at the state; this set the state, then looks
        // at the count: whichever order they ran in, one of them reloads.
        if (wakes_.load() != wakes) {
            load();
        }
    });
}

} // namespace ulsp::session
