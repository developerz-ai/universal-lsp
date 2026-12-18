// What a crash file says and how it is put together. Everything here is safe in a
// signal handler: fixed buffers, no allocation, no locks, no locale.
//
// The format is lines of `key: value`, flushed in two parts, so a handler that
// itself faults while walking a broken stack still leaves the first part:
//
//   ulsp crash 1          <- crash_format
//   version: 0.4.1        who: version, commit, build, platform
//   time: ...             when: time, uptime_ms
//   signal: SIGSEGV (11)  what: signal, fault, exception, thrown_at, message
//   process: daemon       where: process, verb, thread, request, language
//   frames:
//     0x27e0              innermost first, relative to the executable
//     outside             a frame in another module
//   end
#ifndef ULSP_ENGINE_SRC_CRASH_RECORD_HPP
#define ULSP_ENGINE_SRC_CRASH_RECORD_HPP

#include "engine/crash/activity.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace ulsp::crash::detail {

inline constexpr std::string_view crash_format = "ulsp crash 1";
inline constexpr std::size_t max_frames = 64;

/// Text in a fixed array; what does not fit is dropped.
template <std::size_t N>
class FixedText {
public:
    FixedText& operator<<(std::string_view text) noexcept {
        for (const char c : text) {
            if (size_ < N) {
                data_[size_++] = c;
            }
        }
        return *this;
    }

    FixedText& operator<<(std::uint64_t number) noexcept { return digits(number, 10); }

    FixedText& hex(std::uint64_t number) noexcept {
        *this << "0x";
        return digits(number, 16);
    }

    void clear() noexcept { size_ = 0; }

    std::string_view view() const noexcept { return {data_.data(), size_}; }

    /// For a system call that wants a C string; `N` leaves room for the zero.
    const char* c_str() const noexcept { return data_.data(); }

private:
    FixedText& digits(std::uint64_t number, unsigned base) noexcept {
        std::array<char, 20> reversed{};
        std::size_t count = 0;
        do {
            reversed[count++] = "0123456789abcdef"[number % base];
            number /= base;
        } while (number != 0);
        while (count != 0) {
            *this << std::string_view(&reversed[--count], 1);
        }
        return *this;
    }

    std::array<char, N + 1> data_{}; // zero-filled: a shorter text ends in a zero
    std::size_t size_ = 0;
};

/// A crash file's name: `crash-<unix seconds>-<pid>.txt`, both in decimal.
/// `is_crash_file_name` (fields.hpp) accepts exactly these; the seconds have ten
/// digits until 2286, so names sort by age.
template <std::size_t N>
void crash_file_name(FixedText<N>& out, std::uint64_t unix_seconds, std::uint64_t pid) noexcept {
    out << "crash-" << unix_seconds << "-" << pid << ".txt";
}

/// The executable in memory. `base`: what to subtract from an address to get the
/// one its symbols have.
struct Module {
    std::uintptr_t base = 0;
    std::uintptr_t text_begin = 0;
    std::uintptr_t text_end = 0;

    bool has_code(std::uintptr_t address) const noexcept {
        return address >= text_begin && address < text_end;
    }
};

/// Addresses to look up, innermost first: the faulting instruction itself, then
/// for each caller one byte before its return address (inside the call).
struct Frames {
    std::array<std::uintptr_t, max_frames> address{};
    std::size_t count = 0;

    void add(std::uintptr_t a) noexcept {
        if (count < max_frames) {
            address[count++] = a;
        }
    }
};

/// What ended the process.
struct Event {
    std::string_view name; // "SIGSEGV"
    std::uint64_t number = 0;
    /// The address whose access faulted, when there is one.
    const std::uintptr_t* fault = nullptr;
    std::int64_t unix_seconds = 0;
    std::uint64_t uptime_ms = 0;
};

/// Prepared by `install`, completed by a std::terminate, read by the handler.
struct State {
    FixedText<512> identity; // the version, commit, build and platform lines
    std::string_view process = "cli";
    std::string_view verb;
    std::uint64_t started_ms = 0;
    Module module;
    /// Filled by the terminate handler, for the SIGABRT that follows it.
    FixedText<1024> exception; // the exception, thrown_at and message lines
    Frames terminate_frames;
    std::atomic<std::uint64_t> terminating{0}; // the thread, see this_thread_id
    /// Threads that reached std::terminate after it and wait for its abort.
    std::atomic<std::uint32_t> parked{0};
};

State& state() noexcept;

/// A non-zero number naming the calling thread.
std::uint64_t this_thread_id() noexcept;

using RecordText = FixedText<4096>;

/// The first part: everything but the frames.
void write_head(RecordText& out, const State& state, const Event& event,
                const Activity& activity) noexcept;

/// The second part.
void write_frames(RecordText& out, const Module& module, const Frames& frames) noexcept;

/// `YYYY-MM-DDTHH:MM:SSZ`.
void write_time(RecordText& out, std::int64_t unix_seconds) noexcept;

/// std::terminate: what was thrown and from where, then std::abort.
[[noreturn]] void on_terminate() noexcept;

enum class Termination : std::uint8_t {
    first, // this thread records it, through to its abort
    again, // this thread already does: a terminate inside the terminate handler
    other, // another thread does: this one must wait for the process to end
};

/// Who records a std::terminate. One thread only, or a second one's abort could
/// end the process first and be recorded without the first one's exception.
Termination claim_termination() noexcept;

/// `text` on stderr, unless that could block: a full pipe nobody reads must not
/// keep a process alive, and a reader that has gone raises no SIGPIPE. For
/// std::terminate's line only: nothing on the signal path writes to stderr.
/// False when not all of it was written.
bool say(std::string_view text) noexcept;

#if !defined(_WIN32)
/// Whether a signal's `si_code` says the kernel raised it for an instruction (a
/// fault, which recurs when the handler returns), not that a process sent it.
/// Linux numbers a sender's codes 0 and below; Darwin from SI_USER (0x10001) up.
bool from_a_fault(int si_code) noexcept;

/// `say` to `fd`, which is non-blocking for the length of the write (EAGAIN
/// skips the rest) with SIGPIPE blocked (EPIPE does too). The descriptor's flags
/// and the thread's signal mask are restored.
bool say_to(int fd, std::string_view text) noexcept;
#endif

/// Finds the executable. Not async-signal-safe: for `install`.
Module find_module() noexcept;

/// What build_id() (build.hpp) says, from the executable in memory.
std::string_view find_build_id() noexcept;

/// The callers of this function's caller, into `out`.
void capture_here(Frames& out) noexcept;

} // namespace ulsp::crash::detail

#endif // ULSP_ENGINE_SRC_CRASH_RECORD_HPP
