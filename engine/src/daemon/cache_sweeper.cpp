#include "daemon/cache_sweeper.hpp"

#include "engine/cache/sweep.hpp"
#include "engine/crash/crash.hpp"

#include <exception>
#include <string>
#include <system_error>
#include <utility>

namespace ulsp::daemon {

CacheSweeper::CacheSweeper(std::filesystem::path base, std::chrono::seconds ttl, core::Logger& log,
                           const core::Clock& clock)
    : base_(std::move(base)), ttl_(ttl), log_(log), clock_(clock) {}

void CacheSweeper::sweep_if_due() {
    const auto now = clock_.now();
    if (now < next_ || running_) {
        return;
    }
    reap();
    running_ = true;
    try {
        thread_ = std::jthread([this] {
            const crash::ThreadScope thread("cache sweep");
            sweep();
            running_ = false;
        });
    } catch (const std::system_error& e) { // no thread to be had
        running_ = false;
        log_.log(core::LogLevel::warn,
                 std::string("cache sweep: left for the next session: ") + e.what());
        return;
    }
    next_ = now + cache::sweep_interval;
}

void CacheSweeper::reap() {
    if (!running_) {
        join();
    }
}

void CacheSweeper::join() {
    if (thread_.joinable()) {
        thread_.join();
    }
}

void CacheSweeper::sweep() const {
    try {
        cache::SweepPolicy policy;
        policy.ttl = ttl_;
        policy.now = clock_.wall_now();
        const auto report = cache::sweep_if_due(base_, policy);
        if (!report) {
            return;
        }
        for (const auto& warning : report->warnings) {
            log_.log(core::LogLevel::warn, "cache sweep: " + warning);
        }
        for (const auto& e : report->entries) {
            if (e.removed) {
                log_.log(core::LogLevel::info,
                         "cache sweep: removed " + e.dir.string() + " (" + e.reason + ")");
            }
        }
        log_.log(core::LogLevel::info, "cache sweep: removed " + std::to_string(report->removed) +
                                           " caches, " + std::to_string(report->freed) + " bytes");
    } catch (const std::exception& e) {
        log_.log(core::LogLevel::warn, std::string("cache sweep failed: ") + e.what());
    }
}

} // namespace ulsp::daemon
