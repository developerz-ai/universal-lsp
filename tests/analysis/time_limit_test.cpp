// parse/time_limit.hpp: a file that would hold its worker for minutes does not.
#include "analysis/official_languages.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/time_limit.hpp"
#include "endless_text.hpp"
#include "engine/core/error.hpp"
#include "engine/core/thread_time.hpp"
#include "held_clock.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <string_view>
#include <thread>

namespace {

using namespace ulsp::analysis;
using namespace std::chrono_literals;

std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

TEST(TimeLimit, StopsAParseThatRunsPastIt) {
    const auto text = repeated("def f():\n ", 20'000); // over a minute in C++
    parse::TimeLimit limit(50ms);
    const auto tree = parse::parse({.language = test::language("cpp").ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {});
    EXPECT_FALSE(tree.has_value());
    EXPECT_TRUE(limit.over());
}

// Whoever reads a text without a limit of its own has one: `ulsp affected` had none for the
// beginning of a file that is too large to index, and went on until it was killed.
TEST(TimeLimit, ATextWithoutAnEndIsLeftWhereNobodyHoldsALimit) {
    const auto text = test::endless_tsx();
    const auto& tsx = test::language("tsx");
    const parse::ParseRequest request{
        .language = tsx.ts_language(), .bytes = text, .old_tree = nullptr, .included_ranges = {}};
    const test::HeldClock clock(10ms);
    EXPECT_FALSE(parse::parse(request, {}).has_value());
    EXPECT_FALSE(parse::TimeLimit::held()) << "it ends with the text";
    const parse::TimeLimit own(0ms);
    EXPECT_FALSE(parse::parse(request, {}).has_value());
    EXPECT_TRUE(parse::TimeLimit::held()) << "and the one there is goes on";
}

TEST(TimeLimit, StopsTheQueriesOverATreeAlreadyParsed) {
    const auto text = repeated("/// \n", 5'000) + "fn g() {}\n";
    const auto& rust = test::language("rust");
    static_cast<void>(test::extract("rust", "fn f() {}\n")); // its queries are compiled by now
    const auto tree = parse::parse(
        {.language = rust.ts_language(), .bytes = text, .old_tree = nullptr, .included_ranges = {}},
        {});
    ASSERT_TRUE(tree.has_value());
    parse::TimeLimit limit(0ms);
    EXPECT_FALSE(extract::extract_from_tree(rust, tree.value().get(), text, {}).has_value());
}

// The parser's limit ends with the parser: the extraction has its own.
TEST(TimeLimit, TheQueriesStopWhereNobodyHoldsALimit) {
    const auto text = repeated("/// \n", 5'000) + "fn g() {}\n";
    const auto& rust = test::language("rust");
    static_cast<void>(test::extract("rust", "fn f() {}\n")); // its queries are compiled by now
    const auto tree = parse::parse(
        {.language = rust.ts_language(), .bytes = text, .old_tree = nullptr, .included_ranges = {}},
        {});
    ASSERT_TRUE(tree.has_value());
    const test::HeldClock clock(1s);
    EXPECT_FALSE(extract::extract_from_tree(rust, tree.value().get(), text, {}).has_value());
    EXPECT_FALSE(parse::TimeLimit::held());
}

// For a walk of our own over a tree, which polls nothing by itself.
TEST(TimeLimit, CheckStopsAWalkOfOurOwn) {
    EXPECT_NO_THROW(parse::TimeLimit::check()) << "no limit on this thread";
    {
        parse::TimeLimit plenty(1min);
        EXPECT_NO_THROW(parse::TimeLimit::check());
    }
    parse::TimeLimit none(0ms);
    EXPECT_THROW(parse::TimeLimit::check(), ulsp::core::Cancelled);
}

TEST(TimeLimit, APauseCountsForNothing) {
    test::HeldClock clock;
    const parse::TimeLimit limit(50ms); // const, as its owners write it: the thread changes it
    {
        const parse::TimeLimit::Pause pause;
        const parse::TimeLimit::Pause again; // what is paused calls what pauses
        parse::TimeLimit other(60ms);
        clock.pass(60ms);
        EXPECT_TRUE(other.over());
    }
    clock.pass(49ms);
    EXPECT_FALSE(limit.over());
    clock.pass(1ms);
    EXPECT_TRUE(parse::TimeLimit::reached()) << "it is the thread's again, and goes on";
    EXPECT_TRUE(limit.over());
    const parse::TimeLimit::Pause pause;
    EXPECT_FALSE(parse::TimeLimit::reached()) << "a spent limit stops nothing in a pause";
}

// Each file pays for itself alone. In a debug build each query here takes four times this
// limit or more.
TEST(TimeLimit, TheFirstFileOfALanguageDoesNotPayForItsQueries) {
    const auto fresh = parse::LanguageRegistry::official(official_language);
    const auto& language = *fresh.find("typescript");
    const parse::TimeLimit limit(50ms);
    static_cast<void>(language.spec());
    const auto queries = language.queries();
    EXPECT_FALSE(limit.over()) << "its own";
    static_cast<void>(queries.routes());
    EXPECT_FALSE(limit.over()) << "its routes'";
    static_cast<void>(language.highlights());
    static_cast<void>(language.names_query());
    EXPECT_FALSE(limit.over()) << "an editor's";
}

TEST(TimeLimit, CountsTheThreadsOwnTimeAndEndsWithItself) {
    const auto parses = [] {
        return parse::parse({.language = test::language("cpp").ts_language(),
                             .bytes = "int a;",
                             .old_tree = nullptr,
                             .included_ranges = {}},
                            {})
            .has_value();
    };
    ASSERT_TRUE(parses()); // the first use loads the language, on no test's time
    {
        // Far apart from nothing: a busy Linux 7.0 has charged a thread that only waited with
        // 89 ms.
        parse::TimeLimit limit(400ms);
        std::thread([] { // a machine busy with something else
            while (ulsp::core::thread_cpu_time() < 450ms) {
            }
        })
            .join();
        EXPECT_FALSE(limit.over());
        EXPECT_TRUE(parses());
        EXPECT_THROW(parse::TimeLimit(1ms), ulsp::core::InvariantError);
        EXPECT_TRUE(parses()) << "the first one is still the thread's";
    }
    {
        parse::TimeLimit none(0ms);
        EXPECT_FALSE(parses());
    }
    EXPECT_FALSE(parse::TimeLimit::reached());
    EXPECT_TRUE(parses());
}

} // namespace
