#include "crash/record.hpp"

#include <chrono>

#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <pthread.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ulsp::crash::detail {
namespace {

/// A null dereference with an offset is below this; anything above is reported
/// only as "high": a wild pointer may be made of the user's bytes.
constexpr std::uintptr_t near_null = 0x10000;

void line(RecordText& out, std::string_view key, std::string_view value) noexcept {
    if (!value.empty()) {
        out << key << ": " << value << "\n";
    }
}

void two_digits(RecordText& out, unsigned n) noexcept {
    out << (n < 10 ? "0" : "") << std::uint64_t{n};
}

} // namespace

State& state() noexcept {
    static constinit State instance;
    return instance;
}

std::uint64_t this_thread_id() noexcept {
#if defined(__linux__)
    return static_cast<std::uint64_t>(::syscall(SYS_gettid));
#elif defined(__APPLE__)
    std::uint64_t id = 0;
    ::pthread_threadid_np(nullptr, &id);
    return id;
#elif defined(_WIN32)
    return ::GetCurrentThreadId();
#endif
}

void write_time(RecordText& out, std::int64_t unix_seconds) noexcept {
    const std::chrono::sys_seconds at{std::chrono::seconds{unix_seconds}};
    const auto day = std::chrono::floor<std::chrono::days>(at);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss time{at - day};
    out << static_cast<std::uint64_t>(static_cast<int>(date.year())) << "-";
    two_digits(out, static_cast<unsigned>(date.month()));
    out << "-";
    two_digits(out, static_cast<unsigned>(date.day()));
    out << "T";
    two_digits(out, static_cast<unsigned>(time.hours().count()));
    out << ":";
    two_digits(out, static_cast<unsigned>(time.minutes().count()));
    out << ":";
    two_digits(out, static_cast<unsigned>(time.seconds().count()));
    out << "Z";
}

void write_head(RecordText& out, const State& state, const Event& event,
                const Activity& activity) noexcept {
    out << crash_format << "\n" << state.identity.view() << "time: ";
    write_time(out, event.unix_seconds);
    out << "\nuptime_ms: " << event.uptime_ms << "\nsignal: " << event.name << " (" << event.number
        << ")\n";
    if (event.fault != nullptr) {
        out << "fault: ";
        if (*event.fault < near_null) {
            out.hex(*event.fault) << "\n";
        } else {
            out << "high\n";
        }
    }
    if (state.terminating.load(std::memory_order_relaxed) == this_thread_id()) {
        out << state.exception.view();
    }
    line(out, "process", state.process);
    line(out, "verb", state.verb);
    line(out, "thread", activity.thread);
    line(out, "request", activity.request);
    line(out, "language", activity.language);
}

void write_frames(RecordText& out, const Module& module, const Frames& frames) noexcept {
    out << "frames:\n";
    for (std::size_t i = 0; i < frames.count; ++i) {
        out << "  ";
        if (module.has_code(frames.address[i])) {
            out.hex(frames.address[i] - module.base) << "\n";
        } else {
            out << "outside\n";
        }
    }
    out << "end\n";
}

} // namespace ulsp::crash::detail
