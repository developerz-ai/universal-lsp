// A stop asked for on another thread reaches a running parse through tree-sitter's progress
// callback, and the thread's parser is reusable afterwards. The text is one tree-sitter's error
// recovery needs over a minute for: a stop that is not seen ends in the test's timeout, never in
// a finished parse. How soon it is seen is counted: stop_steps_test.cpp.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <latch>
#include <stop_token>
#include <string>
#include <thread>

namespace {

using namespace ulsp::analysis;

std::string endless() {
    std::string out;
    for (int i = 0; i < 20'000; ++i) {
        out += "def f():\n ";
    }
    return out;
}

/// Whether `work(token)` was cancelled, once another thread has asked it to stop.
template <class Work>
bool stops(const Work& work) {
    std::stop_source stop;
    std::latch started(1);
    const std::jthread requester([&] {
        started.wait();
        stop.request_stop();
    });
    started.count_down();
    return work(stop.get_token());
}

TEST(Cancellation, AStopFromAnotherThreadEndsAParse) {
    const auto* language = test::language("cpp").ts_language();
    const std::string text = endless();
    EXPECT_TRUE(stops([&](const std::stop_token& stop) {
        const auto tree = parse::parse(
            {.language = language, .bytes = text, .old_tree = nullptr, .included_ranges = {}},
            stop);
        return !tree.has_value() && tree.error().code() == ulsp::core::ErrorCode::cancelled;
    }));
    // The thread-local parser was reset; the next parse on this thread works.
    EXPECT_TRUE(parse::parse({.language = language,
                              .bytes = "int a = 1;",
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .has_value());
}

TEST(Cancellation, AStopFromAnotherThreadEndsAnExtraction) {
    const auto& language = test::language("cpp");
    const std::string text = endless();
    EXPECT_TRUE(stops([&](const std::stop_token& stop) {
        const ulsp::core::ArenaScope scope;
        const auto facts = extract::extract_file_facts(
            language, text,
            {.registry = nullptr, .stop = stop, .scratch = scope.resource(), .skip = {}});
        return !facts.has_value() && facts.error().code() == ulsp::core::ErrorCode::cancelled;
    }));
}

} // namespace
