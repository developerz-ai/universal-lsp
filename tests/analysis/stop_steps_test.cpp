// How much still runs after a stop is asked for, in steps (steps.hpp), wherever in the work the
// request lands: it is made from inside, at a chosen step. A stretch that never asks shows as a
// large part of the whole; a clock on another thread mostly hit the first moments of a parse, and
// read the machine's load.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <stop_token>
#include <string>

namespace {

using namespace ulsp::analysis;

std::string functions(std::size_t bytes) {
    std::string out;
    out.reserve(bytes + 64);
    for (int i = 0; out.size() < bytes; ++i) {
        out += "function f" + std::to_string(i) + "(a, b) { return g(a) + b * " +
               std::to_string(i) + "; }\n";
    }
    return out;
}

/// `work(token)`, which says whether it was cancelled, stopped at each twentieth of the part of it
/// that ends at `until`: the most that ran after a stop, as a part of the whole.
template <class Work>
double most_after_a_stop(const Work& work, double until = 1) {
    constexpr int stops = 20;
    EXPECT_FALSE(work(std::stop_token{})); // compiles what is compiled once
    const auto whole =
        static_cast<double>(ulsp::test::steps_of([&] { (void)work(std::stop_token{}); }));
    double most = 0;
    for (int i = 0; i < stops; ++i) {
        const double at = whole * until * (i + 0.5) / stops;
        std::stop_source stop;
        std::uint64_t asked = 0;
        {
            const ulsp::test::AtStep request(static_cast<std::uint64_t>(at), [&] {
                asked = ulsp::test::steps();
                stop.request_stop();
            });
            EXPECT_TRUE(work(stop.get_token())) << "stopped at " << at << " of " << whole;
        }
        most = std::max(most, static_cast<double>(ulsp::test::steps() - asked) / whole);
    }
    return most;
}

// tree-sitter asks every hundred operations. What it does not ask in is the balancing of the
// finished tree's root, 1.2% of a parse whatever its size.
TEST(StopSteps, AParseStopsWhereverItIs) {
    const std::string text = functions(8'000);
    const auto* language = test::language("javascript").ts_language();
    EXPECT_LE(most_after_a_stop([&](const std::stop_token& stop) {
                  return !parse::parse({.language = language,
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       stop)
                              .has_value();
              }),
              0.03);
}

// The parse and the queries stop when asked. What is made of their matches does not ask, nor do the
// types of a file this small, but between the two it is asked. A superseded job may hold its worker
// for as long as the longer of them: some 0.15 ms a KB in a release build, so over half a second
// for the largest file that is read (SkipPolicy::max_bytes); the types ask every few ms.
TEST(StopSteps, AnExtractionStopsWhereverItIs) {
    const std::string text = functions(4'000);
    const auto& language = test::language("javascript");
    const auto most = most_after_a_stop([&](const std::stop_token& stop) {
        const ulsp::core::ArenaScope scope;
        return !extract::extract_file_facts(
                    language, text,
                    {.registry = nullptr, .stop = stop, .scratch = scope.resource(), .skip = {}})
                    .has_value();
    });
    EXPECT_LE(most, 0.3); // 0.27 with gcc
}

// A query is asked at each match, and by tree-sitter in between: a long table matches nothing.
TEST(StopSteps, AQueryStopsWhereNothingMatches) {
    std::string text = "const table = [";
    for (int i = 0; i < 2'000; ++i) {
        text += "1,\n";
    }
    text += "];\n";
    const auto& language = test::language("javascript");
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {});
    ASSERT_TRUE(tree.has_value());
    const TSNode root = ts_tree_root_node(tree.value().get());
    const auto queries = language.queries();
    EXPECT_LE(most_after_a_stop([&](const std::stop_token& stop) {
                  return parse::run_query(queries.extraction(), root, text,
                                          {.stop = stop, .locals = nullptr},
                                          [](const parse::Match&) {})
                      .cancelled;
              }),
              0.03);
}

// Stopped in its query, the index of a file's locals is not made of what was found so far.
TEST(StopSteps, ALocalsQueryStoppedIsNotIndexed) {
    const std::string text = functions(4'000);
    const auto& language = test::language("javascript");
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {});
    ASSERT_TRUE(tree.has_value());
    const TSNode root = ts_tree_root_node(tree.value().get());
    const auto queries = language.queries();
    ASSERT_NE(queries.locals(), nullptr);
    EXPECT_LE(most_after_a_stop(
                  [&](const std::stop_token& stop) {
                      parse::RunResult run;
                      (void)parse::LocalsIndex::build(*queries.locals(), root, text,
                                                      {.stop = stop, .locals = nullptr}, run);
                      return run.cancelled;
                  },
                  0.4),
              0.03);
}

} // namespace
