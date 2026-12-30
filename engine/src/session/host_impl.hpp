// Private to WorkspaceHost's translation units: what a loaded workspace holds,
// and how any thread hands the host thread a task.
#ifndef ULSP_ENGINE_SRC_SESSION_HOST_IMPL_HPP
#define ULSP_ENGINE_SRC_SESSION_HOST_IMPL_HPP

#include "engine/core/start_thread.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/workspace_host.hpp"

#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ulsp::session {

/// Everything a loaded workspace holds; destroyed index first (it
/// checkpoints through the pools), then the watch, the lock, the pools.
struct WorkspaceHost::Loaded {
    /// Bulk indexing, below everything else on the machine.
    std::unique_ptr<core::BackgroundPool> bulk_pool;
    /// What a request waits for, at the priority of the request.
    std::unique_ptr<core::BackgroundPool> pool;
    std::unique_ptr<CacheWriterLock> lock;
    std::unique_ptr<CheckpointWatch> watch;
    /// The languages `index` was opened with.
    std::shared_ptr<const analysis::parse::LanguageRegistry> languages;
    std::unique_ptr<indexer::WorkspaceIndex> index;
    std::vector<std::string> live;
    std::uint64_t live_epoch = ~std::uint64_t{0};
    std::uint64_t reloads = 0;
    /// Logged already: a deleted cache cannot be written anew for now.
    bool cache_refused = false;
    /// Why the last checkpoint failed, until one is written.
    std::string save_problem;
    /// `index->replaced()` when the pools' threads last gave their heaps back. nullopt:
    /// they hold what an index closed since left there.
    std::optional<std::uint64_t> returned = 0;
    /// They did once the index was whole: what indexed it is not needed for a save.
    bool returned_whole = false;
    /// What `memory_bytes` was estimated of.
    std::size_t estimated_symbols = 0;
    bool estimated_live = false;
    /// Since when files are to be read, and how many at the most; nullopt once none is.
    std::optional<std::chrono::steady_clock::time_point> behind_since;
    std::size_t most_behind = 0;
    /// Logged already: that the index is whole.
    bool told_whole = false;

    CacheRole role() const noexcept { return lock->held() ? CacheRole::writer : CacheRole::reader; }

    Loaded() = default;
    ~Loaded() = default;
    Loaded(const Loaded&) = delete;
    Loaded& operator=(const Loaded&) = delete;
    Loaded(Loaded&&) = delete;
    Loaded& operator=(Loaded&&) = delete;
};

template <class F>
auto WorkspaceHost::post(F fn)
    -> std::future<decltype(fn(std::declval<const std::stop_token&>()))> {
    using T = decltype(fn(std::declval<const std::stop_token&>()));
    auto promise = std::make_shared<std::promise<T>>();
    std::future<T> future = promise->get_future();
    {
        const std::scoped_lock lock(queue_mutex_);
        queue_.emplace_back([promise, fn = std::move(fn)](const std::stop_token& stop) mutable {
            try {
                if constexpr (std::is_void_v<T>) {
                    fn(stop);
                    promise->set_value();
                } else {
                    promise->set_value(fn(stop));
                }
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
        });
        if (!running_) {
            if (thread_.joinable()) {
                thread_.join(); // the previous one exited by itself
            }
            try {
                thread_ = core::start_thread([this](const std::stop_token& stop) { run(stop); });
            } catch (...) {
                queue_.pop_back(); // no thread: the next request starts one
                throw;
            }
            running_ = true; // `run` waits for queue_mutex_ before it reads this
        }
    }
    queue_cv_.notify_all();
    return future;
}

} // namespace ulsp::session

#endif // ULSP_ENGINE_SRC_SESSION_HOST_IMPL_HPP
