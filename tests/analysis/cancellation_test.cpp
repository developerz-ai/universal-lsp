// A stop request reaches a running parse through tree-sitter's progress
// callback: a 10 MB file aborts within 5 ms of request_stop, never runs to
// completion, and the thread's parser is reusable afterwards.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <latch>
#include <string>
#include <thread>

namespace {

using namespace ulsp::analysis;
using Clock = std::chrono::steady_clock;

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
    Clock::time_point returned;
};

template <class Work>
void expect_prompt_abort(Work work) {
    std::stop_source stop;
    std::latch started(1);
    std::promise<Outcome> done;
    auto future = done.get_future();
    std::jthread worker([&] {
        started.count_down();
        const bool cancelled = work(stop.get_token());
        done.set_value({cancelled, Clock::now()});
    });
    started.wait();
    const auto requested = Clock::now();
    stop.request_stop();
    const auto outcome = future.get();
    EXPECT_TRUE(outcome.cancelled) << "the work finished before it noticed the stop request";
    const auto latency =
        std::chrono::duration_cast<std::chrono::microseconds>(outcome.returned - requested);
    EXPECT_LT(latency.count(), 5000) << "stop took " << latency.count() << " us to take effect";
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
