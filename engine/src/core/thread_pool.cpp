#include "engine/core/thread_pool.hpp"

#include "engine/core/cgroup.hpp"
#include "engine/core/heap.hpp"
#include "engine/crash/crash.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iterator>
#include <string>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <pthread/qos.h>
#endif

namespace ulsp::core {

bool TaskHandle::done() const {
    return valid() && done_.wait_for(std::chrono::seconds{0}) == std::future_status::ready;
}

void TaskHandle::wait() const {
    if (!valid()) {
        throw InvariantError("core::TaskHandle::wait", "wait() on an empty TaskHandle",
                             "only wait on handles returned by a pool's submit()");
    }
    done_.get();
}

namespace detail {

TaskHandle handle_for(QueuedTask& task) {
    return {task.stop, task.run.get_future().share()};
}

namespace {

/// The lane whose worker this thread is; null off every pool.
thread_local const Lane* current_lane = nullptr;

/// Completes each task's handle as `Cancelled` without running its body.
void complete_cancelled(std::deque<QueuedTask>& tasks) {
    for (auto& task : tasks) {
        task.stop.request_stop();
        task.run(task.stop.get_token());
    }
    tasks.clear();
}

} // namespace

namespace {

#if defined(__linux__)
/// Nice steps a background thread runs below the thread that created it.
constexpr int background_nice = 10;
constexpr int max_nice = 19;
// <linux/ioprio.h>: (class << 13) | level; class 2 is best effort, 7 its lowest.
constexpr long ioprio_who_process = 1;
constexpr long ioprio_best_effort_lowest = (2L << 13) | 7;
#endif

/// Best effort (see Priority): a refusal leaves the thread at normal priority.
/// Lower, never starved: no SCHED_IDLE and no idle I/O class, because the
/// background pool also runs the demand indexing a waiting request needs
/// (session/demand.hpp) — under a build on every core those would never run.
void lower_this_thread() noexcept {
#if defined(__linux__)
    const auto tid = static_cast<id_t>(::gettid());
    errno = 0;
    const int nice = ::getpriority(PRIO_PROCESS, tid);
    if (errno == 0) {
        ::setpriority(PRIO_PROCESS, tid, std::min(nice + background_nice, max_nice));
    }
    ::syscall(SYS_ioprio_set, ioprio_who_process, tid, ioprio_best_effort_lowest);
#elif defined(__APPLE__)
    // The lowest place in the default class. Not PRIO_DARWIN_BG, nor the utility class: the
    // kernel makes each disk read of theirs wait (85 ms, 40 ms) while anything else on the
    // machine reads, and a first question beside a build waited 90 s for 1500 files.
    ::pthread_set_qos_class_self_np(QOS_CLASS_DEFAULT, QOS_MIN_RELATIVE_PRIORITY);
#elif defined(_WIN32)
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}

} // namespace

Lane::Lane(std::size_t threads, Priority priority)
    : running_(threads, std::stop_source{std::nostopstate}),
      to_stop_(threads, std::stop_source{std::nostopstate}) {
    if (threads == 0) {
        throw InvariantError("core::Lane", "a worker pool needs at least one thread",
                             "size pools with core::thread_count(), which never returns 0");
    }
    threads_.reserve(threads);
    for (std::size_t slot = 0; slot < threads; ++slot) {
        threads_.emplace_back([this, slot, priority](const std::stop_token& stop) {
            const crash::ThreadScope thread(priority == Priority::background ? "background worker"
                                                                             : "worker");
            if (priority == Priority::background) {
                lower_this_thread();
            }
            work(stop, slot);
        });
    }
}

Lane::~Lane() {
    cancel();
    threads_.clear(); // join, each jthread
    // Every push after cancel() completed on the spot: nothing is left queued.
}

void Lane::cancel() {
    cancel_queued();
    stop_running();
}

void Lane::cancel_queued() {
    std::deque<QueuedTask> window;
    std::deque<QueuedTask> fifo;
    {
        const std::scoped_lock lock(mutex_);
        stopping_ = true;
        window.swap(window_);
        fifo.swap(fifo_);
    }
    complete_cancelled(window);
    complete_cancelled(fifo);
}

void Lane::stop_running() {
    {
        const std::scoped_lock lock(mutex_);
        std::ranges::copy(running_, to_stop_.begin());
    }
    for (auto& source : to_stop_) {
        source.request_stop();
    }
    for (auto& thread : threads_) {
        thread.request_stop(); // wakes idle workers so the join can finish
    }
}

void Lane::release_free_heaps() {
    {
        const std::scoped_lock lock(mutex_);
        ++release_;
    }
    ready_.notify_all();
}

bool Lane::owns_this_thread() const noexcept {
    return current_lane == this;
}

void Lane::push(QueuedTask task) {
    {
        const std::scoped_lock lock(mutex_);
        if (!stopping_) {
            fifo_.push_back(std::move(task));
            ready_.notify_one();
            return;
        }
    }
    // Completed here, not queued: the pusher may be this lane's only worker,
    // about to wait on the handle.
    task.stop.request_stop();
    task.run(task.stop.get_token());
}

std::optional<QueuedTask> Lane::pop_locked() {
    if (window_.empty()) {
        const auto take = static_cast<std::ptrdiff_t>(std::min(lpt_window, fifo_.size()));
        std::move(fifo_.begin(), fifo_.begin() + take, std::back_inserter(window_));
        fifo_.erase(fifo_.begin(), fifo_.begin() + take);
        std::ranges::stable_sort(window_, std::ranges::greater{}, &QueuedTask::cost);
    }
    if (window_.empty()) {
        return std::nullopt;
    }
    QueuedTask task = std::move(window_.front());
    window_.pop_front();
    return task;
}

void Lane::work(const std::stop_token& stop, std::size_t slot) {
    current_lane = this;
    std::uint64_t released = 0;
    bool worked = false;
    for (;;) {
        std::optional<QueuedTask> task;
        {
            std::unique_lock lock(mutex_);
            if ((worked || released != release_) && fifo_.empty() && window_.empty()) {
                // Going idle: an idle thread runs no allocator code, so what its
                // tasks freed would stay resident until it works again. Once per
                // idle spell, or once asked — never a timer (zero idle wake-ups).
                worked = false;
                released = release_;
                lock.unlock();
                release_thread_heap();
                lock.lock();
            }
            if (!ready_.wait(lock, stop, [&] {
                    return !fifo_.empty() || !window_.empty() || released != release_;
                })) {
                return;
            }
            task = pop_locked();
            if (!task) {
                continue; // asked to collect, or another worker took it before this one
            }
            running_[slot] = task->stop;
        }
        task->run(task->stop.get_token());
        worked = true;
        const std::scoped_lock lock(mutex_);
        running_[slot] = std::stop_source{std::nostopstate};
    }
}

} // namespace detail

BackgroundPool::BackgroundPool(std::size_t threads, Priority priority)
    : threads_(threads), lane_(threads, priority) {}

std::size_t thread_count(unsigned hardware, std::optional<unsigned> cgroup_cpus,
                         const char* max_threads_env) {
    std::size_t limit = std::max(hardware, 1U);
    if (cgroup_cpus) {
        limit = std::min<std::size_t>(limit, std::max(*cgroup_cpus, 1U));
    }
    if (max_threads_env != nullptr) {
        const std::string_view text(max_threads_env);
        std::size_t requested = 0;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), requested);
        if (ec != std::errc{} || end != text.data() + text.size() || requested == 0) {
            throw ConfigError("core::thread_count",
                              "ULSP_MAX_THREADS='" + std::string(text) +
                                  "' is not a positive integer",
                              "unset ULSP_MAX_THREADS, or set it to a thread count >= 1");
        }
        limit = std::min(limit, requested);
    }
    return limit;
}

std::size_t available_threads(const char* max_threads_env) {
    return thread_count(std::thread::hardware_concurrency(), cgroup_cpu_limit(), max_threads_env);
}

std::size_t default_thread_count() {
    return available_threads(std::getenv("ULSP_MAX_THREADS"));
}

} // namespace ulsp::core
