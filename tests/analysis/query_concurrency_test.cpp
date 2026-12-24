// Queries compile on whichever worker first needs them, so two languages' (or
// two documents') queries compile at once. Their regex predicates must not
// race: the TSan step of `bin/check --deep` fails on any data race, benign or not.
#include "analysis/parse/query_runner.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <latch>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace ulsp::analysis;

TEST(QueryConcurrency, RegexPredicatesCompileOnManyThreadsAtOnce) {
    const parse::Language& lang = test::language("python");
    // Every letter and digit, each a first use in this process: that is when the
    // standard library writes its per-character conversion cache.
    std::string chars;
    for (char c = 'a'; c <= 'z'; ++c) {
        chars += c;
        chars += static_cast<char>(c - 'a' + 'A');
    }
    for (char c = '0'; c <= '9'; ++c) {
        chars += c;
    }
    const std::string query =
        R"((identifier) @name (#match? @name "^[_)" + chars + "]+(" + chars + R"()?$"))";
    constexpr std::size_t kThreads = 16;
    std::latch start(kThreads);
    std::vector<int> compiled(kThreads, 0);
    {
        std::vector<std::jthread> threads;
        for (std::size_t i = 0; i < kThreads; ++i) {
            threads.emplace_back([&, i] {
                start.arrive_and_wait();
                const parse::CompiledQuery one(lang.ts_language(), query, "concurrent");
                compiled[i] = 1;
            });
        }
    }
    EXPECT_EQ(std::vector<int>(kThreads, 1), compiled);
}

} // namespace
