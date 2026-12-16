// The half of WorkspaceHost that posts work to the host thread on a client's
// behalf, and the waiting a request does for it. The work itself is
// workspace_host.cpp.
#include "session/host_impl.hpp"

namespace ulsp::session {
namespace {

using namespace std::chrono_literals;

/// How often a waiting request looks at its stop token.
constexpr auto stop_poll = 20ms;

} // namespace

Answerable WorkspaceHost::wait(std::future<indexer::SnapshotPtr> done, const std::stop_token& stop,
                               std::chrono::milliseconds deadline) const {
    const auto until = std::chrono::steady_clock::now() + deadline;
    while (done.wait_for(stop_poll) != std::future_status::ready) {
        if (stop.stop_requested()) {
            throw core::Cancelled("session::WorkspaceHost", "the request was cancelled",
                                  "expected after a client cancel");
        }
        if (std::chrono::steady_clock::now() >= until) {
            const std::scoped_lock lock(status_mutex_);
            return Answerable{latest_, true};
        }
    }
    return Answerable{done.get(), false};
}

Answerable WorkspaceHost::prepare(const Demand& demand, const std::stop_token& stop,
                                  std::chrono::milliseconds deadline) {
    interact();
    return wait(post([this, demand](const std::stop_token& host_stop) {
                    auto snapshot = this->demand(demand, host_stop);
                    interact(); // the idle time counts from the end of a request
                    return snapshot;
                }),
                stop, deadline);
}

Answerable WorkspaceHost::prepare_if_loaded(const Demand& demand, const std::stop_token& stop,
                                            std::chrono::milliseconds deadline) {
    interact();
    return wait(post([this, demand](const std::stop_token& host_stop) {
                    return loaded_ ? this->demand(demand, host_stop) : indexer::SnapshotPtr{};
                }),
                stop, deadline);
}

Answerable WorkspaceHost::settle(const std::stop_token& stop, std::chrono::milliseconds deadline) {
    interact();
    return wait(post([this](const std::stop_token& /*host_stop*/) {
                    ensure_loaded();
                    auto snapshot = settle_now();
                    interact();
                    return snapshot;
                }),
                stop, deadline);
}

void WorkspaceHost::load() {
    interact();
    // Fire and forget: ensure_loaded publishes a failure to status() itself.
    static_cast<void>(post([this](const std::stop_token& /*host_stop*/) { ensure_loaded(); }));
}

void WorkspaceHost::wake() {
    touch();             // attach state, not a request: eviction counts from last_interaction
    wakes_.fetch_add(1); // an eviction queued or under way reloads after itself
    if (state() == HostState::evicted) {
        load();
    }
}

void WorkspaceHost::integrate_disk() {
    if (!loaded()) {
        return; // no thread for a hint; below, an unload may have come first
    }
    static_cast<void>(post([this](const std::stop_token& /*host_stop*/) {
        if (loaded_) {
            settle_now();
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
