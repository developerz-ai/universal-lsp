// A stop request reaches a running parse through tree-sitter's progress
// callback: a 10 MB file aborts within 5 ms of request_stop, never runs to
// completion, and the thread's parser is reusable afterwards.
//
// The 5 ms is the worker's own CPU time after the request (Linux): how much
// work runs before the stop is noticed. Wall clock would also count every
// moment the scheduler leaves the worker off-core, which on a loaded machine
// or CI runner is tens of milliseconds the code under test does not control.
//
// One sample proves nothing either way. On a virtual machine the clock also runs
// while the host has taken the core: a bare loop that only polls the token reads
// 5 ms or more in up to 0.5% of its stops, a parse in up to 4%. And a stretch of work that
// never polls is hit only as often as it runs. So the bound is judged on many stops.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <latch>
#include <stop_token>
#include <string>
#include <thread>

#if defined(__linux__)
#include <pthread.h>

#include <ctime>
#endif

namespace {

using namespace ulsp::analysis;
using std::chrono::microseconds;

// The clock the budget is measured on: a thread's CPU time where the platform
// exposes another thread's CPU clock, wall time elsewhere.
#if defined(__linux__)
microseconds cpu_now(clockid_t clock) {
    timespec ts{};
    EXPECT_EQ(::clock_gettime(clock, &ts), 0);
    return std::chrono::duration_cast<microseconds>(std::chrono::seconds(ts.tv_sec) +
                                                    std::chrono::nanoseconds(ts.tv_nsec));
}
#endif

std::string synthetic_source(std::size_t bytes) {
    std::string out;
    out.reserve(bytes + 64);
    for (int i = 0; out.size() < bytes; ++i) {
        out += "function f" + std::to_string(i) + "(a, b) { return g(a) + b * " +
               std::to_string(i) + "; }\n";
    }
    return out;
}

struct Outcome {
    bool cancelled = false;
    microseconds returned{};
};

enum class StopBudget { within, slow, uncertain, invalid };

// Publication lies between samples, giving upper and lower bounds on latency.
StopBudget classify_stop_budget(microseconds before, microseconds after, microseconds returned) {
    if (before > after || before > returned) {
        return StopBudget::invalid;
    }
    if (returned - before < microseconds{5000}) {
        return StopBudget::within;
    }
    if (returned >= after && returned - after >= microseconds{5000}) {
        return StopBudget::slow;
    }
    return StopBudget::uncertain;
}

TEST(Cancellation, MeasurementClassifiesPublicationBracket) {
    EXPECT_EQ(classify_stop_budget(microseconds{100}, microseconds{6100}, microseconds{7100}),
              StopBudget::uncertain);
    EXPECT_EQ(classify_stop_budget(microseconds{100}, microseconds{101}, microseconds{5099}),
              StopBudget::within);
    EXPECT_EQ(classify_stop_budget(microseconds{100}, microseconds{101}, microseconds{5101}),
              StopBudget::slow);
    EXPECT_EQ(classify_stop_budget(microseconds{100}, microseconds{101}, microseconds{5100}),
              StopBudget::uncertain);
    EXPECT_EQ(classify_stop_budget(microseconds{100}, microseconds{101}, microseconds{99}),
              StopBudget::invalid);
}

template <class Work>
void expect_prompt_abort(Work work) {
    constexpr int wanted = 20;
    constexpr int slow_allowed = 4; // noise alone gets past this about once in 400 runs
    constexpr int max_attempts = 200;
    int judged = 0;
    int slow = 0;
    std::string slow_stops;
    for (int attempt = 0; attempt < max_attempts && judged < wanted; ++attempt) {
        std::stop_source stop;
        std::latch started(1);
        std::latch sampled(1);
        std::promise<Outcome> done;
        auto future = done.get_future();
#if defined(__linux__)
        const auto now_on_worker = [] { return cpu_now(CLOCK_THREAD_CPUTIME_ID); };
#else
        const auto now_on_worker = [] {
            return std::chrono::duration_cast<microseconds>(
                std::chrono::steady_clock::now().time_since_epoch());
        };
#endif
        std::jthread worker([&] {
            started.count_down();
            const bool cancelled = work(stop.get_token());
            done.set_value({cancelled, now_on_worker()});
            sampled.wait();
        });

        // Release before the jthread joins, including on fatal assertion exits.
        struct ReleaseWorker {
            std::latch& sampled;

            ~ReleaseWorker() { sampled.count_down(); }
        } release_worker{sampled};

        started.wait();
#if defined(__linux__)
        clockid_t worker_clock{};
        ASSERT_EQ(::pthread_getcpuclockid(worker.native_handle(), &worker_clock), 0);
        const auto now_at_stop = [&] { return cpu_now(worker_clock); };
#else
        const auto now_at_stop = now_on_worker;
#endif
        // Bracket publication. The callback runs after the stop flag is set, so
        // its sample alone could omit arbitrary post-stop worker CPU time. The
        // earlier sample conservatively includes any requester scheduling delay.
        const auto before = now_at_stop();
        microseconds after{};
        const std::stop_callback on_stop(stop.get_token(), [&] { after = now_at_stop(); });
        stop.request_stop();
        const auto outcome = future.get();
        ASSERT_TRUE(outcome.cancelled) << "the work finished before it noticed the stop request";
        const auto verdict = classify_stop_budget(before, after, outcome.returned);
        ASSERT_NE(verdict, StopBudget::invalid);
        if (verdict == StopBudget::uncertain) {
            continue;
        }
        ++judged;
        if (verdict == StopBudget::slow) {
            ++slow;
            slow_stops += " " + std::to_string((outcome.returned - after).count());
        }
    }
    ASSERT_EQ(judged, wanted) << "the requester was descheduled too often to tell";
    EXPECT_LE(slow, slow_allowed) << "of " << wanted
                                  << " stops took 5 ms or more of the worker's CPU time, in us:"
                                  << slow_stops;
}

TEST(Cancellation, TenMegabyteParseAbortsWithinFiveMilliseconds) {
    const auto source = synthetic_source(std::size_t{10} << 20);
    const auto* language = test::language("javascript").ts_language();
    expect_prompt_abort([&](const std::stop_token& stop) {
        auto r = parse::parse(
            {.language = language, .bytes = source, .old_tree = nullptr, .included_ranges = {}},
            stop);
        return !r.has_value() && r.error().code() == ulsp::core::ErrorCode::cancelled;
    });
    // The thread-local parser was reset; the next parse on this thread works.
    auto again = parse::parse(
        {.language = language, .bytes = "let a = 1;", .old_tree = nullptr, .included_ranges = {}},
        {});
    EXPECT_TRUE(again.has_value());
}

TEST(Cancellation, ExtractionOfALargeFileAbortsWithinFiveMilliseconds) {
    const auto source = synthetic_source(std::size_t{10} << 20);
    const auto& language = test::language("javascript");
    expect_prompt_abort([&](const std::stop_token& stop) {
        const ulsp::core::ArenaScope scope;
        auto r = extract::extract_file_facts(language, source,
                                             {.registry = nullptr,
                                              .stop = stop,
                                              .scratch = scope.resource(),
                                              .skip = {.max_bytes = source.size(),
                                                       .minified_line_bytes = 1000,
                                                       .minified_average_line = 200}});
        return !r.has_value() && r.error().code() == ulsp::core::ErrorCode::cancelled;
    });
}

} // namespace
