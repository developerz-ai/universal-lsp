// Queries compile on whichever worker first needs them, so two languages' (or
// two documents') queries compile at once. Their regex predicates must not
// race: the TSan step of `bin/check --deep` fails on any data race, benign or not.
#include "analysis/parse/parser_pool.hpp"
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

// The copies of an open file's tree are let go on the threads that answer, while the file's own is
// edited: each asks who else has a subtree.
TEST(TreeConcurrency, CopiesOfOneTreeAreEditedAndLetGoAtOnce) {
    const parse::Language& lang = test::language("python");
    const std::string text = "x = (1 + 2) * 3\n\n\ndef f(a, b):\n    return a + b\n";
    const auto parsed = parse::parse({lang.ts_language(), text, nullptr, {}}, {});
    ASSERT_TRUE(parsed);
    const TSTree* const tree = parsed.value().get();
    constexpr std::size_t kThreads = 4;
    std::latch start(kThreads);
    {
        std::vector<std::jthread> threads;
        for (std::size_t i = 0; i < kThreads; ++i) {
            threads.emplace_back([&] {
                start.arrive_and_wait();
                for (int round = 0; round < 500; ++round) {
                    const parse::TreeHandle copy{ts_tree_copy(tree)};
                    const TSInputEdit edit{0, 0, 1, {0, 0}, {0, 0}, {0, 1}};
                    ts_tree_edit(copy.get(), &edit);
                }
            });
        }
    }
    EXPECT_EQ(ts_node_end_byte(ts_tree_root_node(tree)), text.size());
}

} // namespace
