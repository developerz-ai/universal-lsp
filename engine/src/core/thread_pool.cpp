#include "engine/core/thread_pool.hpp"

#include "engine/core/heap.hpp"
#include "engine/crash/crash.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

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

Lane::Lane(std::size_t threads, bool lpt, Priority priority)
    : lpt_(lpt), running_(threads, std::stop_source{std::nostopstate}),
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
    if (lpt_ && window_.empty()) {
        const auto take = static_cast<std::ptrdiff_t>(std::min(lpt_window, fifo_.size()));
        std::move(fifo_.begin(), fifo_.begin() + take, std::back_inserter(window_));
        fifo_.erase(fifo_.begin(), fifo_.begin() + take);
        std::ranges::stable_sort(window_, std::ranges::greater{}, &QueuedTask::cost);
    }
    auto& source = lpt_ ? window_ : fifo_;
    if (source.empty()) {
        return std::nullopt;
    }
    QueuedTask task = std::move(source.front());
    source.pop_front();
    return task;
}

void Lane::work(const std::stop_token& stop, std::size_t slot) {
    current_lane = this;
    bool worked = false;
    for (;;) {
        std::optional<QueuedTask> task;
        {
            std::unique_lock lock(mutex_);
            if (worked && fifo_.empty() && window_.empty()) {
                // Going idle: an idle thread runs no allocator code, so what its
                // tasks freed would stay resident until it works again. Once per
                // idle spell — never a timer (zero idle wake-ups).
                worked = false;
                lock.unlock();
                release_thread_heap();
                lock.lock();
            }
            if (!ready_.wait(lock, stop, [this] { return !fifo_.empty() || !window_.empty(); })) {
                return;
            }
            task = pop_locked();
            if (!task) {
                continue; // another worker took it between wake-up and pop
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

namespace {

/// splitmix64 finaliser: sequential FileIds must spread across workers.
constexpr std::uint64_t mix(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

} // namespace

InteractivePool::InteractivePool(std::size_t threads) {
    if (threads == 0) {
        throw InvariantError("core::InteractivePool", "a worker pool needs at least one thread",
                             "size pools with core::thread_count(), which never returns 0");
    }
    lanes_.reserve(threads);
    for (std::size_t i = 0; i < threads; ++i) {
        lanes_.push_back(std::make_unique<detail::Lane>(1, false));
    }
}

InteractivePool::~InteractivePool() {
    // Every queue first: a stop callback on one lane may wait on a handle
    // queued on another.
    for (auto& lane : lanes_) {
        lane->cancel_queued();
    }
    for (auto& lane : lanes_) {
        lane->stop_running();
    }
    // `lanes_` is destroyed next: each lane joins, every lane already stopped.
}

void InteractivePool::release_free_heaps() {
    for (auto& lane : lanes_) {
        // Any task will do: a worker releases its heap when it runs out of them.
        lane->push(detail::make_task([](const std::stop_token& /*stop*/) {}, 0));
    }
}

std::size_t InteractivePool::worker_for(FileId document) const noexcept {
    return static_cast<std::size_t>(mix(document.value()) % lanes_.size());
}

BackgroundPool::BackgroundPool(std::size_t threads, Priority priority)
    : threads_(threads), lane_(threads, true, priority) {}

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

std::optional<unsigned> parse_cgroup_cpu_max(std::string_view contents) {
    while (!contents.empty() && (contents.back() == '\n' || contents.back() == ' ')) {
        contents.remove_suffix(1);
    }
    const auto bad = [&] {
        return ConfigError("core::parse_cgroup_cpu_max",
                           "cgroup cpu.max reads '" + std::string(contents) +
                               "', expected '<quota|max> <period>'",
                           "report the kernel version; set ULSP_MAX_THREADS meanwhile");
    };
    const auto space = contents.find(' ');
    if (space == std::string_view::npos) {
        throw bad();
    }
    const std::string_view quota_text = contents.substr(0, space);
    const std::string_view period_text = contents.substr(space + 1);
    const auto parse = [&](std::string_view text) {
        std::uint64_t value = 0;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (ec != std::errc{} || end != text.data() + text.size()) {
            throw bad();
        }
        return value;
    };
    const std::uint64_t period = parse(period_text);
    if (period == 0) {
        throw bad();
    }
    if (quota_text == "max") {
        return std::nullopt;
    }
    const std::uint64_t cpus = (parse(quota_text) + period - 1) / period;
    return static_cast<unsigned>(std::clamp<std::uint64_t>(cpus, 1, 1U << 16U));
}

namespace {

std::optional<std::string> read_text(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Absent off Linux or without cgroup v2.
std::optional<unsigned> live_cgroup_cpus() {
    const auto self = read_text("/proc/self/cgroup");
    if (!self) {
        return std::nullopt;
    }
    return cgroup_cpu_limit("/sys/fs/cgroup", *self);
}

} // namespace

std::optional<unsigned> cgroup_cpu_limit(const std::filesystem::path& cgroup_root,
                                         std::string_view proc_self_cgroup) {
    std::optional<std::string_view> relative;
    while (!proc_self_cgroup.empty() && !relative) {
        const auto newline = proc_self_cgroup.find('\n');
        const std::string_view line = proc_self_cgroup.substr(0, newline);
        if (line.starts_with("0::")) {
            relative = line.substr(3);
        }
        proc_self_cgroup.remove_prefix(newline == std::string_view::npos ? proc_self_cgroup.size()
                                                                         : newline + 1);
    }
    // A cgroup outside this namespace's root reads as "/../..": not under
    // `cgroup_root`, so there is nothing here to read.
    if (!relative) {
        return std::nullopt;
    }
    while (relative->starts_with('/')) {
        relative->remove_prefix(1);
    }
    const std::filesystem::path relative_path(*relative);
    if (std::ranges::any_of(relative_path, [](const auto& part) { return part == ".."; })) {
        return std::nullopt;
    }
    // Leaf to root: a level without a cpu.max (the root never has one) sets no
    // limit of its own, and a child's "max" still inherits its parent's quota.
    std::optional<unsigned> tightest;
    std::filesystem::path dir = cgroup_root;
    std::size_t levels = 0;
    for (const auto& part : relative_path) {
        if (!part.empty()) {
            dir /= part;
            ++levels;
        }
    }
    for (std::size_t level = 0; level <= levels; ++level, dir = dir.parent_path()) {
        if (const auto max = read_text(dir / "cpu.max")) {
            if (const auto cpus = parse_cgroup_cpu_max(*max)) {
                tightest = tightest ? std::min(*tightest, *cpus) : *cpus;
            }
        }
    }
    return tightest;
}

std::size_t default_thread_count() {
    return thread_count(std::thread::hardware_concurrency(), live_cgroup_cpus(),
                        std::getenv("ULSP_MAX_THREADS"));
}

} // namespace ulsp::core
