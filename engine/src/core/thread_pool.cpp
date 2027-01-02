#include "engine/core/thread_pool.hpp"

#include "engine/core/cgroup.hpp"
#include "engine/core/heap.hpp"
#include "engine/core/start_thread.hpp"
#include "engine/crash/crash.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <numeric>
#include <string>
#include <system_error>
#include <utility>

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

namespace detail {

TaskHandle handle_for(QueuedTask& task) {
    return {task.stop, task.body.get_future().share()};
}

namespace {

/// The lane whose worker this thread is, and which one of it; null off every pool.
thread_local Lane* current_lane = nullptr;
thread_local std::size_t current_slot = 0;

/// Completes each task's handle as `Cancelled` without running its body.
void complete_cancelled(std::deque<QueuedTask>& tasks) {
    for (auto& task : tasks) {
        task.stop.request_stop();
        task.run();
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

int nice_of_this_thread() noexcept {
#if defined(__linux__)
    errno = 0;
    const int nice = ::getpriority(PRIO_PROCESS, static_cast<id_t>(::gettid()));
    return errno == 0 ? nice : 0;
#else
    return 0;
#endif
}

/// Best effort (see Priority): a refusal leaves the thread at normal priority. `above`: the nice
/// value it is to be below.
/// Lower, never starved: no SCHED_IDLE and no idle I/O class, because the
/// background pool also runs the demand indexing a waiting request needs
/// (session/demand.hpp) — under a build on every core those would never run.
void lower_this_thread([[maybe_unused]] int above) noexcept {
#if defined(__linux__)
    const auto tid = static_cast<id_t>(::gettid());
    ::setpriority(PRIO_PROCESS, tid, std::min(above + background_nice, max_nice));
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

void no_thread(const std::system_error& refused) {
    throw IoError("core::start_thread", "cannot start a thread: " + refused.code().message(),
                  "raise the limit on threads (`ulimit -u`, the pids limit of the container, "
                  "TasksMax of the service), or set ULSP_MAX_THREADS lower");
}

Lane::Lane(std::size_t threads, Priority priority)
    : priority_(priority), nice_(nice_of_this_thread()), running_(threads, nullptr),
      free_slots_(threads), threads_(threads) {
    if (threads == 0) {
        throw InvariantError("core::Lane", "a worker pool needs at least one thread",
                             "size pools with core::thread_count(), which never returns 0");
    }
    std::iota(free_slots_.rbegin(), free_slots_.rend(), std::size_t{0});
    const std::scoped_lock lock(mutex_);
    start_worker_locked();
}

void Lane::start_worker_locked() {
    const std::size_t slot = free_slots_.back();
    const auto body = [this, slot, released = release_](const std::stop_token& stop) {
        const bool lower = priority_ == Priority::background;
        const crash::ThreadScope thread(lower ? "background worker" : "worker");
        if (lower) {
            lower_this_thread(nice_);
        }
        work(stop, slot, released);
    };
    threads_[slot] = start_thread(body);
    free_slots_.pop_back();
    ++idle_;
}

bool Lane::start_if_short_locked() noexcept {
    if (fifo_.size() + window_.size() <= idle_ || free_slots_.empty()) {
        return false;
    }
    try {
        start_worker_locked();
        return true;
    } catch (const std::exception&) {
        // At a limit of the system, of threads or of memory: those there are do the work, and the
        // next task tries again.
        return false;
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

std::optional<std::stop_source> Lane::next_to_stop() {
    const std::scoped_lock lock(mutex_);
    for (const RunningTask* innermost : running_) {
        for (const RunningTask* task = innermost; task != nullptr; task = task->waiting) {
            if (!task->stop.stop_requested()) {
                return task->stop;
            }
        }
    }
    return std::nullopt;
}

void Lane::stop_running() {
    // Ends: nothing was queued any more when `stopping_` was set, so no task begins.
    while (auto task = next_to_stop()) {
        task->request_stop();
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
            static_cast<void>(start_if_short_locked());
            ready_.notify_one();
            return;
        }
    }
    // Completed here, not queued: the pusher may be this lane's only worker,
    // about to wait on the handle.
    task.stop.request_stop();
    task.run();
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

void Lane::run_if_queued(const std::stop_source& awaited) {
    std::optional<QueuedTask> task;
    RunningTask running;
    {
        const std::scoped_lock lock(mutex_);
        for (auto* queue : {&window_, &fifo_}) {
            const auto at = std::ranges::find_if(
                *queue, [&](const QueuedTask& queued) { return queued.stop == awaited; });
            if (at != queue->end()) {
                task = std::move(*at);
                queue->erase(at);
                break;
            }
        }
        if (!task) {
            return;
        }
        running = {task->stop, running_[current_slot]};
        running_[current_slot] = &running;
    }
    task->run();
    const std::scoped_lock lock(mutex_);
    running_[current_slot] = running.waiting;
}

void Lane::work(const std::stop_token& stop, std::size_t slot, std::uint64_t released) {
    current_lane = this;
    current_slot = slot;
    bool worked = false;
    for (;;) {
        std::optional<QueuedTask> task;
        RunningTask running;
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
            --idle_;
            running.stop = task->stop;
            running_[slot] = &running;
        }
        task->run([this, slot] { ran(slot); });
        worked = true;
    }
}

void Lane::ran(std::size_t slot) {
    const std::scoped_lock lock(mutex_);
    running_[slot] = nullptr;
    ++idle_;
}

} // namespace detail

bool TaskHandle::done() const {
    return valid() && done_.wait_for(std::chrono::seconds{0}) == std::future_status::ready;
}

void TaskHandle::wait() const {
    if (!valid()) {
        throw InvariantError("core::TaskHandle::wait", "wait() on an empty TaskHandle",
                             "only wait on handles returned by a pool's submit()");
    }
    if (detail::current_lane != nullptr) {
        detail::current_lane->run_if_queued(stop_);
    }
    done_.get();
}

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
