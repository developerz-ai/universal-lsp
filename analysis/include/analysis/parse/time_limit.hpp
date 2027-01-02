// The most processor time one file may take. Error recovery and queries over
// deeply nested text grow with the square of the nesting, and a file of a few
// hundred kilobytes can hold a worker for minutes.
#ifndef ULSP_ANALYSIS_PARSE_TIME_LIMIT_HPP
#define ULSP_ANALYSIS_PARSE_TIME_LIMIT_HPP

#include <chrono>
#include <optional>

namespace ulsp::analysis::parse {

/// Far above any file somebody wrote (a megabyte parses in well under a second).
inline constexpr std::chrono::milliseconds kMaxFileTime = std::chrono::seconds{10};

/// While one is alive on a thread, parse() and run_query() on that thread stop as
/// if asked to once `cpu` of its processor time is spent. Not nested.
class TimeLimit {
public:
    explicit TimeLimit(std::chrono::milliseconds cpu);
    ~TimeLimit();
    TimeLimit(const TimeLimit&) = delete;
    TimeLimit& operator=(const TimeLimit&) = delete;
    TimeLimit(TimeLimit&&) = delete;
    TimeLimit& operator=(TimeLimit&&) = delete;

    /// Sticky: true from the first look past the limit on.
    bool over() const noexcept;

    /// Whether the thread has one, and it is not paused.
    static bool held() noexcept;

    /// over() of the thread's limit; false without one.
    static bool reached() noexcept;

    /// For our own walks over a tree: throws core::Cancelled when reached().
    static void check();

    /// While one is alive, what the thread does counts for no limit and none stops it:
    /// it is not the file's. The first file of a language would pay for the plugin that
    /// is loaded and the queries that are compiled for all of them, and on a slow machine
    /// lose its symbols for it.
    class Pause {
    public:
        Pause();
        ~Pause();
        Pause(const Pause&) = delete;
        Pause& operator=(const Pause&) = delete;
        Pause(Pause&&) = delete;
        Pause& operator=(Pause&&) = delete;

    private:
        const TimeLimit* limit_; // the thread's; nullptr when it has none, or is paused already
        std::chrono::nanoseconds from_{0};
    };

    /// While one is alive, the limits made on this thread go by `clock`, not by its processor
    /// time. For a test: how much of that some work takes, a busy machine has a part in.
    class ByClock {
    public:
        using Clock = std::chrono::nanoseconds (*)() noexcept;
        explicit ByClock(Clock clock) noexcept;
        ~ByClock();
        ByClock(const ByClock&) = delete;
        ByClock& operator=(const ByClock&) = delete;
        ByClock(ByClock&&) = delete;
        ByClock& operator=(ByClock&&) = delete;
    };

private:
    // The thread changes them through its pointer to the limit, which its owner may well
    // have declared const: mutable, or that change would be undefined.
    mutable std::chrono::steady_clock::time_point next_look_;
    mutable std::chrono::nanoseconds deadline_; // in the thread's processor time
    mutable bool over_ = false;
};

/// The limit the thread has or, where it has none, one of kMaxFileTime. parse() and the extraction
/// hold it, so that no text is read without an end, whoever asks: what error recovery takes grows
/// with the square of a text that is no code of its language, to 7 s for 50 KB.
class DefaultLimit {
public:
    DefaultLimit() {
        if (!TimeLimit::held()) {
            own_.emplace(kMaxFileTime);
        }
    }

private:
    std::optional<TimeLimit> own_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_TIME_LIMIT_HPP
